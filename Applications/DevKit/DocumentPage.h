#pragma once
#include "Properties.h"
#include "VisualPanel.h"
#include "Editor/Preferences.h"
#include <wx/stc/stc.h>
#include <wx/treectrl.h>
#include <wx/simplebook.h>

namespace kit {
class DocumentPage final : public wxPanel {
public:
    DocumentPage(wxWindow* parent, schuimm::editor::Session& owner,
                 std::shared_ptr<schuimm::editor::Document> document,
                 schuimm::editor::Preferences& prefs, std::function<void()> changed, std::function<void()> picked);
    VisualPanel* visual = nullptr;
    void design();
    bool designing() const { return visual && pages_->GetSelection() == 0; }
    void focusProperty(const std::string& pointer);
    std::shared_ptr<schuimm::editor::Document> doc;
    void sync();
    void navigate(const schuimm::editor::Problem& problem);
    void find(bool replace, bool all = false);
    void repeat(bool backwards);
    void complete();
    void signature();
    void indent(bool out);
    bool selectSymbol(std::size_t index);
    void setupSource();
    void refreshStyle();
    void renderScript();
    void updateCaret();
    bool script() const { return script_; }
    void goTo();
    void showSource(bool visible);
    wxStyledTextCtrl* editor() { return source_; }
private:
    void modify(schuimm::editor::Change action, bool setNull = false);
    schuimm::editor::Session& session_;
    std::function<void()> changed_;
    wxStyledTextCtrl* source_;
    wxTreeCtrl* tree_;
    const schuimm::editor::SourcePreferences& prefs_;
    bool script_ = false, choosing_ = false;
    wxStaticText* position_ = nullptr;
    std::vector<wxTreeItemId> symbols_;
    wxChoice* mode_ = nullptr;
    wxSimplebook* pages_;
    wxStaticText* state_;
    bool syncing_ = false;
    std::string rendered_, pendingProperty_;
    wxString term_;
};
} // namespace kit

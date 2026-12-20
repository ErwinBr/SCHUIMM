#pragma once
#include "Properties.h"
#include <wx/stc/stc.h>
#include <wx/treectrl.h>
#include <wx/simplebook.h>

namespace kit {
class DocumentPage final : public wxPanel {
public:
    DocumentPage(wxWindow* parent, schuimm::editor::Session& owner,
                 std::shared_ptr<schuimm::editor::Document> document, std::function<void()> changed);
    std::shared_ptr<schuimm::editor::Document> doc;
    void sync();
    void navigate(const schuimm::editor::Problem& problem);
    void find(bool replace);
    void goTo();
    void showSource(bool visible);
    wxStyledTextCtrl* editor() { return source_; }
private:
    void modify(schuimm::editor::Change action, bool setNull = false);
    schuimm::editor::Session& session_;
    std::function<void()> changed_;
    wxStyledTextCtrl* source_;
    wxTreeCtrl* tree_;
    wxChoice* mode_;
    wxSimplebook* pages_;
    wxStaticText* state_;
    bool syncing_ = false;
    std::string rendered_;
    wxString term_;
};
} // namespace kit

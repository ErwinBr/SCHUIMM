#include "RigDialogs.h"
#include "Design.h"
#include "Editor/Resources.h"
#include <wx/msgdlg.h>
#include <wx/textdlg.h>

namespace kit {
using namespace schuimm::editor;
using namespace schuimm::editor::visual;

std::optional<std::string> askNodeName(wxWindow* parent, const wxString& title, std::string name,
                                       const std::function<schuimm::Status(const std::string&)>& check)
{
    while (true) {
        // OK with an empty name is not a cancellation.
        wxTextEntryDialog dialog(parent,"Node name",title,text(name));
        if (dialog.ShowModal()!=wxID_OK) return {};
        name=utf8(dialog.GetValue());
        const auto good=name.empty() ? schuimm::makeError(schuimm::ErrorCode::InvalidArgument,"Enter a name.") : check(name);
        if (good) return name;
        wxMessageBox(text(good.error().message),title,wxOK | wxICON_WARNING,parent);
    }
}
std::optional<Children> askChildren(wxWindow* parent, const std::string& removed, std::size_t attached, const std::string& above)
{
    const bool one=attached==1;
    wxMessageDialog dialog(parent,(one ? wxString("One node is") : wxString::Format("%zu nodes are",attached))+" attached to "+text(removed)+
        ". Delete "+(one ? "it" : "them")+" too, or keep "+(one ? "it" : "them")+
        (above.empty() ? wxString(" without a parent") : ", attached to "+text(above))+"?\n\n"
        "What you keep has the same values, but may move because its parent is gone.","Delete Node",wxYES_NO | wxCANCEL | wxICON_QUESTION);
    dialog.SetYesNoCancelLabels(one ? "Delete Both" : "Delete All","Keep "+wxString(one ? "It" : "Them"),"Cancel");
    const int answer=dialog.ShowModal();
    if (answer==wxID_YES) return Children::Delete;
    if (answer==wxID_NO) return Children::Attach;
    return {};
}
std::optional<std::string> createRig(wxWindow* parent)
{
    auto root=roomSource(initialSource(Kind::Rig,""));
    const auto answer=wxMessageBox("Add a first node named root now? Everything else can be attached to it. You can also add nodes later in Design.",
                                   "New Rig",wxYES_NO | wxCANCEL | wxICON_QUESTION,parent);
    if (answer==wxCANCEL) return {};
    if (answer==wxYES) root["nodes"].push_back({{"name","root"}});
    return root.dump(2)+"\n";
}
} // namespace kit

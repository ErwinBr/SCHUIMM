#include "RigDialogs.h"
#include "Design.h"
#include "Editor/Resources.h"
#include <algorithm>
#include <wx/choicdlg.h>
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
std::optional<std::size_t> askOne(wxWindow* parent, const wxString& title, const wxString& question, const std::vector<std::string>& options,
                                  std::size_t initial)
{
    wxArrayString labels;
    for (const auto& option : options) labels.Add(text(option));
    wxSingleChoiceDialog dialog(parent,question,title,labels);
    dialog.SetSelection(int(initial));
    // The native size cuts off everything longer than the title.
    int wide=0;
    for (const auto& label : labels) wide=std::max(wide,dialog.GetTextExtent(label).x);
    const auto size=dialog.GetSize();
    dialog.SetSize(std::clamp(wide+dialog.FromDIP(100),std::max(size.x,dialog.FromDIP(320)),std::max(size.x,dialog.FromDIP(640))),
                   size.y+std::min(int(options.size()),8)*dialog.GetCharHeight());
    dialog.CentreOnParent();
    if (options.empty() || dialog.ShowModal()!=wxID_OK || dialog.GetSelection()<0) return {};
    return std::size_t(dialog.GetSelection());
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

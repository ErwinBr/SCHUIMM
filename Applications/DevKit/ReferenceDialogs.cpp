#include "ReferenceDialogs.h"
#include "Design.h"
#include <algorithm>
#include <map>
#include <wx/choice.h>
#include <wx/scrolwin.h>

namespace kit {
using namespace schuimm::editor::visual;
wxString listed(const std::vector<std::string>& names, std::size_t most)
{
    wxString out;
    for (std::size_t i=0;i<names.size() && i<most;++i) out+=(i ? ", " : "")+text(names[i]);
    if (names.size()>most) out+=wxString::Format(" and %zu more",names.size()-most);
    return out;
}
namespace {
wxString scriptWarning(const NameUses& uses)
{
    if (uses.scripts.empty()) return {};
    Keys files;
    for (const auto& use : uses.scripts) files.insert(use.path);
    return "\n\nThese scripts contain such a name as text and are not changed: "+
        listed({files.begin(),files.end()})+".";
}
// Confirms the removal of `lost` and asks for a replacement of every name still in use.
bool resolveRemoval(wxWindow* parent, const NameWords& words, const std::vector<std::string>& lost, const NameUses& uses,
                    std::vector<std::string> remaining, NameResolution& how)
{
    how.remove=true;
    std::map<std::string,std::vector<std::string>> used;
    for (const auto& use : uses.uses) {
        if (!std::ranges::binary_search(lost,use.name)) continue;
        auto& files=used[use.name];
        if (!std::ranges::contains(files,use.path)) files.push_back(use.path);
    }
    if (used.empty())
        return wxMessageBox((lost.size()==1 ? "Remove "+wxString(words.one)+" "+text(lost.front())+"?" :
            wxString::Format("Remove %zu %s? ",lost.size(),words.many)+listed(lost))+scriptWarning(uses),
            words.title,wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,parent)==wxYES;
    constexpr std::size_t mostRows=200;
    if (remaining.empty() || used.size()>mostRows) {
        wxMessageBox((remaining.empty() ? wxString::Format("%s still use these %s, and no other %s remains to replace them: ",
            words.users,words.many,words.one) :
            wxString::Format("%zu of these %s are still used. Remove or replace fewer at a time: ",used.size(),words.many))+listed(lost),
            words.title,wxOK | wxICON_WARNING,parent);
        return false;
    }
    std::ranges::sort(remaining);
    wxArrayString options;
    options.Add("Choose a replacement...");
    for (const auto& name : remaining) options.Add(text(name));
    wxDialog dialog(parent,wxID_ANY,words.inUse,wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* message=new wxStaticText(&dialog,wxID_ANY,wxString::Format("%s still use the %s below. Choose the %s that replaces "
        "each of them. The replacement and the removal are one undo step.",words.users,words.many,words.one)+scriptWarning(uses));
    message->Wrap(dialog.FromDIP(460));
    layout->Add(message,0,wxEXPAND | wxALL,pad);
    auto* body=new wxScrolledWindow(&dialog,wxID_ANY);
    body->SetScrollRate(0,dialog.FromDIP(gap));
    auto* grid=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    grid->AddGrowableCol(1);
    std::map<std::string,wxChoice*> choices;
    for (const auto& [name,files] : used) {
        auto* choice=new wxChoice(body,wxID_ANY,wxDefaultPosition,wxDefaultSize,options);
        choice->SetSelection(0);
        choice->SetToolTip("Used by "+listed(files));
        property(grid,choice,text(name)+" ("+listed(files,1)+")");
        choices[name]=choice;
    }
    body->SetSizer(grid);
    body->SetMinSize({std::max(grid->GetMinSize().x,dialog.FromDIP(460)),std::min(grid->GetMinSize().y+pad,dialog.FromDIP(320))});
    layout->Add(body,1,wxEXPAND | wxLEFT | wxRIGHT,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    auto update=[&] {
        dialog.FindWindow(wxID_OK)->Enable(std::ranges::all_of(choices,[](const auto& entry){return entry.second->GetSelection()>0;}));
    };
    dialog.Bind(wxEVT_CHOICE,[&](wxCommandEvent& event) {
        // The first choice is a sensible start for the others.
        auto* changed=dynamic_cast<wxChoice*>(event.GetEventObject());
        if (changed) for (const auto& [name,choice] : choices) if (choice->GetSelection()==0) choice->SetSelection(changed->GetSelection());
        update();
    });
    update();
    dialog.SetSizerAndFit(layout);
    if (dialog.ShowModal()!=wxID_OK) return false;
    for (const auto& [name,choice] : choices) how.replace[name]=utf8(choice->GetStringSelection());
    return true;
}
} // namespace

bool settleReferences(wxWindow* parent, const NameWords& words, const std::vector<std::string>& lost, const NameUses& uses,
                      std::vector<std::string> remaining, NameResolution& how)
{
    // A missing or conflicting document refuses the edit, whatever the answers would be.
    if (!uses.conflicts.empty()) { how.remove=true; return true; }
    if (!lost.empty()) {
        if (!resolveRemoval(parent,words,lost,uses,std::move(remaining),how)) return false;
    } else if (!uses.scripts.empty() && wxMessageBox("Rename the "+wxString(words.one)+"?"+scriptWarning(uses),words.title,
                                                     wxYES_NO | wxICON_QUESTION,parent)!=wxYES) return false;
    if (uses.unreadable.empty()) return true;
    how.ignoreUnreadable=acceptUnreadable(parent,words.title,words.many,uses.unreadable);
    return how.ignoreUnreadable;
}
bool acceptUnreadable(wxWindow* parent, const wxString& title, const char* many, const std::vector<UncheckedResource>& unreadable)
{
    wxString files;
    for (const auto& entry : unreadable) files+="\n"+text(entry.path)+(entry.pointer.empty() ? wxString() : "   "+text(entry.pointer));
    return wxMessageBox(wxString::Format("These resources may use the %s, but contain errors that hide what they use:",many)+files+
        "\n\nContinue without checking them? They are not changed.",title,wxYES_NO | wxNO_DEFAULT | wxICON_WARNING,parent)==wxYES;
}
} // namespace kit

#include "AnimationDialogs.h"
#include "Design.h"
#include "Editor/Resources.h"
#include "Resource/ResourceName.h"
#include <wx/checkbox.h>
#include <wx/choicdlg.h>
#include <wx/msgdlg.h>

namespace kit {
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
namespace animation=schuimm::animation;

std::optional<NewClip> askClip(wxWindow* parent, const Animation& view)
{
    const auto taken=[&](const std::string& name) { return view.clip(name)!=nullptr; };
    wxDialog dialog(parent,wxID_ANY,"New Clip",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* grid=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    grid->AddGrowableCol(1);
    auto* name=new wxTextCtrl(&dialog,wxID_ANY,text(freeName("idle",taken)));
    property(grid,name,"Name");
    auto* fps=numericField(&dialog,std::to_string(NewClip{}.fps));
    fps->SetToolTip("How many timeline frames are played each second");
    property(grid,fps,"Frames per second");
    layout->Add(grid,0,wxEXPAND | wxALL,pad);
    auto* loop=new wxCheckBox(&dialog,wxID_ANY,"Loop in the game");
    loop->SetValue(NewClip{}.loop);
    layout->Add(loop,0,wxLEFT | wxRIGHT,pad);
    auto* note=new wxStaticText(&dialog,wxID_ANY,"");
    note->SetMinSize(dialog.FromDIP(wxSize(340,18)));
    layout->Add(note,0,wxEXPAND | wxALL,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    NewClip result;
    auto read=[&] {
        result={utf8(name->GetValue()),0,loop->GetValue()};
        long value=0;
        wxString message;
        if (result.name.empty()) message="Enter a name.";
        else if (!schuimm::json::isValidIdentifier(result.name)) message="Use letters, digits and underscores. Start with a letter or underscore.";
        else if (taken(result.name)) message="This animation already has a clip with that name.";
        else if (!fps->GetValue().ToCLong(&value) || value<animation::minClipFps || value>animation::maxClipFps)
            message=wxString::Format("Enter %d to %d frames per second.",animation::minClipFps,animation::maxClipFps);
        result.fps=int(value);
        note->SetLabelText(message);
        dialog.FindWindow(wxID_OK)->Enable(message.empty());
        return message.empty();
    };
    dialog.Bind(wxEVT_TEXT,[&](wxCommandEvent&) { read(); });
    read();
    dialog.SetSizerAndFit(layout);
    name->SetFocus();
    name->SelectAll();
    if (dialog.ShowModal()!=wxID_OK || !read()) return {};
    return result;
}

std::optional<std::string> askReplacement(wxWindow* parent, const Animation& view, const AnimationAlias& alias)
{
    wxArrayString names, paths;
    for (const auto& other : view.aliases) if (other.name!=alias.name) {
        names.Add(text(other.name));
        paths.Add(text(other.name+"   "+other.path));
    }
    const auto used=alias.uses==1 ? wxString("One exposure uses ") : wxString::Format("%zu exposures use ",alias.uses);
    if (names.empty()) {
        wxMessageBox(used+text(alias.name)+". Add the spritesheet that replaces it first, or remove these exposures.","Remove Spritesheet",
                     wxOK | wxICON_WARNING,parent);
        return {};
    }
    const int chosen=wxGetSingleChoiceIndex(used+text(alias.name)+". Choose the spritesheet that replaces it.\n"
        "It must have sprites with the same names.","Remove Spritesheet",paths,parent);
    if (chosen<0) return {};
    return utf8(names[std::size_t(chosen)]);
}

std::optional<std::string> createAnimation(wxWindow* parent)
{
    auto root=roomSource(initialSource(Kind::Animation,""));
    const auto answer=wxMessageBox("Add the first clip now? You can also add clips later in Design.","New Animation",
                                   wxYES_NO | wxCANCEL,parent);
    if (answer==wxCANCEL) return {};
    if (answer==wxYES) {
        const auto clip=askClip(parent,{});
        if (!clip) return {};
        root["clips"][clip->name]={{"fps",clip->fps},{"loop",clip->loop},{"frames",schuimm::json::Json::array()}};
    }
    return root.dump(2)+"\n";
}
} // namespace kit

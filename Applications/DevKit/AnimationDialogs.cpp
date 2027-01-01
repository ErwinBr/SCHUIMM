#include "AnimationDialogs.h"
#include "Design.h"
#include "Editor/Resources.h"
#include "Resource/ResourceName.h"
#include <wx/checkbox.h>
#include <wx/choicdlg.h>
#include <wx/combobox.h>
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

std::optional<NewEvent> askEvent(wxWindow* parent, const Animation& view, const EventRules& rules, NewEvent initial, bool rename)
{
    wxDialog dialog(parent,wxID_ANY,rename ? "Rename Event" : "Add Event",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* grid=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    grid->AddGrowableCol(1);
    wxArrayString used;
    for (const auto& name : eventNames(view)) used.Add(text(name));
    auto* name=new wxComboBox(&dialog,wxID_ANY,text(initial.name),wxDefaultPosition,dialog.FromDIP(wxSize(240,-1)),used);
    name->SetToolTip("For example footstep. Scripts react to an event by this name.");
    property(grid,name,"Event");
    wxTextCtrl* frame=nullptr;
    if (!rename) {
        frame=numericField(&dialog,std::to_string(initial.frame));
        property(grid,frame,"Timeline frame");
    }
    layout->Add(grid,0,wxEXPAND | wxALL,pad);
    auto* note=new wxStaticText(&dialog,wxID_ANY,"");
    note->SetMinSize(dialog.FromDIP(wxSize(400,18)));
    layout->Add(note,0,wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    NewEvent result=initial;
    auto read=[&] {
        result.name=utf8(name->GetValue());
        wxULongLong_t value=result.frame;
        wxString message;
        bool good=false;
        if (result.name.empty()) message="Enter a name, or choose one that this animation uses.";
        else if (!schuimm::json::isValidIdentifier(result.name)) message="Use letters, digits and underscores. Start with a letter or underscore.";
        else if (result.name.size()>animation::maxClipEventNameBytes) message=wxString::Format("Use at most %zu characters.",animation::maxClipEventNameBytes);
        else if (frame && (!frame->GetValue().ToULongLong(&value) || !rules.allows(value)))
            message=text("Enter a frame from 0 to "+std::to_string(rules.last())+".");
        else {
            good=true;
            if (frame && value==rules.length && value) message="This is the end of the clip, after its last frame.";
        }
        result.frame=value;
        note->SetLabelText(message);
        dialog.FindWindow(wxID_OK)->Enable(good);
        return good;
    };
    dialog.Bind(wxEVT_TEXT,[&](wxCommandEvent&) { read(); });
    dialog.Bind(wxEVT_COMBOBOX,[&](wxCommandEvent&) { read(); });
    read();
    dialog.SetSizerAndFit(layout);
    name->SetFocus();
    name->SelectAll();
    if (dialog.ShowModal()!=wxID_OK || !read()) return {};
    return result;
}
std::optional<EventFix> askDisplaced(wxWindow* parent, const std::vector<DisplacedEvent>& events)
{
    constexpr std::size_t most=10;
    std::string message=events.size()==1 ? "This change leaves an event without its frame:\n" : "This change leaves "+std::to_string(events.size())+" events without their frame:\n";
    for (std::size_t i=0;i<events.size() && i<most;++i) {
        const auto& event=events[i];
        message+="\n"+event.name+" at frame "+std::to_string(event.from);
        // Its drawing is gone and the next one took its place.
        if (event.to==event.from && !event.atEnd) message+=" would stay there, on another drawing";
        else message+=std::string(" would move to ")+(event.atEnd ? "the end of the clip, frame " : "frame ")+std::to_string(event.to);
    }
    if (events.size()>most) message+="\nand "+std::to_string(events.size()-most)+" more";
    message+=events.size()==1 ? "\n\nMove or delete it, or cancel the change." : "\n\nMove or delete them, or cancel the change.";
    wxMessageDialog dialog(parent,text(message),"Events",wxYES_NO | wxCANCEL | wxICON_QUESTION);
    const wxString which=events.size()==1 ? "Event" : "Events";
    dialog.SetYesNoCancelLabels("Move "+which,"Delete "+which,"Cancel");
    const int answer=dialog.ShowModal();
    if (answer==wxID_YES) return EventFix::Move;
    if (answer==wxID_NO) return EventFix::Remove;
    return {};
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

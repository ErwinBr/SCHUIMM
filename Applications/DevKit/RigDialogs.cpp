#include "RigDialogs.h"
#include "Design.h"
#include "Editor/Resources.h"
#include "ReferenceDialogs.h"
#include <algorithm>
#include <map>
#include <set>
#include <wx/choicdlg.h>
#include <wx/choice.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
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
namespace {
// The name of a file without its folder and extension, as Project Explorer shows it.
std::string shortName(const std::string& path, Kind kind)
{
    const auto file=path.substr(path.rfind('/')+1);
    const auto end=suffix(kind);
    return file.ends_with(end) ? file.substr(0,file.size()-end.size()) : file;
}
// All questions about the clips in one dialog. `how` has the earlier answers, and gets the new ones.
bool askClips(wxWindow* parent, const Session& owner, const std::string& rig, const RigEdit& edit, const ClipReport& report, ClipResolution& how)
{
    const auto gone=edit.removed();
    const auto renames=edit.renamed();
    std::map<std::string,int> same;
    for (const auto& clip : report.clips) ++same[shortName(clip.path,Kind::Clip)];
    const auto label=[&](const std::string& path) { const auto name=shortName(path,Kind::Clip); return same[name]>1 ? path : name; };
    std::vector<std::string> own;
    std::map<std::string,std::vector<const AffectedClip*>> lost; // Deleted node -> the clips that animate it.
    for (const auto& clip : report.clips) {
        if (clip.standing==AffectedClip::Own) own.push_back(label(clip.path));
        for (const auto& track : clip.tracks) if (std::ranges::contains(gone,track.node))
            if (auto& clips=lost[track.node]; clips.empty() || clips.back()!=&clip) clips.push_back(&clip);
    }

    constexpr std::size_t mostRows=200;
    if (lost.size()+report.clips.size()-own.size()>mostRows) {
        wxMessageBox("Too many nodes and clips are involved. Change fewer nodes at a time.","Keyframe Clips",wxOK | wxICON_WARNING,parent);
        return false;
    }

    wxDialog dialog(parent,wxID_ANY,"Keyframe Clips",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    const int pad=dialog.FromDIP(margin),space=dialog.FromDIP(gap),width=dialog.FromDIP(480);
    auto* body=new wxScrolledWindow(&dialog,wxID_ANY);
    body->SetScrollRate(0,space);
    auto* stack=new wxBoxSizer(wxVERTICAL);
    const auto say=[&](const wxString& words,bool heading=false) {
        auto* line=new wxStaticText(body,wxID_ANY,words);
        if (heading) line->SetFont(font(dialog,Style::Heading));
        line->Wrap(width);
        stack->Add(line,0,wxEXPAND | wxTOP,heading ? pad : space);
    };
    const auto table=[&] {
        auto* grid=new wxFlexGridSizer(2,space,pad);
        grid->AddGrowableCol(1);
        stack->Add(grid,0,wxEXPAND | wxTOP,space);
        return grid;
    };
    const auto addChoice=[&](wxFlexGridSizer* grid,const wxArrayString& options,int chosen,const wxString& title,const wxString& name,const wxString& tip) {
        auto* choice=new wxChoice(body,wxID_ANY,wxDefaultPosition,wxDefaultSize,options);
        choice->SetSelection(std::max(chosen,0));
        choice->SetName(name);
        choice->SetToolTip(tip);
        property(grid,choice,title);
        return choice;
    };

    if (gone.empty()) say("Clips move nodes by their name. Before "+text(renames.begin()->first)+" becomes "+text(renames.begin()->second)+", decide about these clips.");
    else say(lost.size()==1 ? "Clips move "+text(lost.begin()->first)+", which you are deleting. Decide what happens to them."
                            : wxString("Clips move nodes that you are deleting. Decide what happens to them."));

    std::map<std::string,wxChoice*> heirs;
    std::vector<std::string> stay;
    for (const auto& node : edit.root["nodes"]) if (node.is_object() && node.contains("name") && node["name"].is_string())
        if (auto name=node["name"].get<std::string>(); !name.empty() && !std::ranges::contains(stay,name)) stay.push_back(std::move(name));
    if (!lost.empty()) {
        say("Movement of deleted nodes",true);
        say("A track is the movement of one value, such as the rotation of a node. Delete these tracks, or let another node move that way.");
        wxArrayString options;
        options.Add("Choose...");
        options.Add("Delete the tracks");
        for (const auto& name : stay) options.Add("Use them for "+text(name));
        auto* grid=table();
        for (const auto& [name,clips] : lost) {
            std::vector<std::string> files,details;
            for (const auto* clip : clips) {
                files.push_back(label(clip->path));
                auto line=clip->path+":";
                for (const auto& track : clip->tracks) if (track.node==name) line+=" "+track.property;
                details.push_back(line);
            }
            int chosen=how.discard.contains(name) ? 1 : 0;
            if (const auto old=how.replace.find(name); old!=how.replace.end())
                if (const auto at=std::ranges::find(stay,old->second); at!=stay.end()) chosen=2+int(at-stay.begin());
            wxString tip;
            for (const auto& line : details) tip+=(tip.empty() ? "" : "\n")+text(line);
            heirs[name]=addChoice(grid,options,chosen,text(name)+" ("+listed(files,2)+")","Tracks of "+text(name),tip);
        }
    }

    std::map<std::string,wxTextCtrl*> copies;
    std::map<std::string,wxChoice*> loose;
    const auto some=[&](AffectedClip::Standing standing) { return std::ranges::contains(report.clips,standing,&AffectedClip::standing); };
    if (some(AffectedClip::Shared)) {
        say("Clips that other rigs play too",true);
        say("These clips stay as they are. Actors with this rig get a changed copy, with this name:");
        auto* grid=table();
        for (const auto& clip : report.clips) if (clip.standing==AffectedClip::Shared) {
            std::vector<std::string> others;
            for (const auto& user : clip.others) others.push_back(shortName(user.actor,Kind::Actor));
            const auto old=how.copies.find(clip.path);
            auto* box=new wxTextCtrl(body,wxID_ANY,text(shortName(old!=how.copies.end() ? old->second : copyOfClip(owner,clip.path,rig),Kind::Clip)));
            box->SetName("Copy of "+text(label(clip.path)));
            box->SetToolTip("A new clip in the folder of "+text(clip.path));
            property(grid,box,text(label(clip.path))+" (also played by "+listed(others,2)+")");
            copies[clip.path]=box;
        }
    }
    if (some(AffectedClip::Unbound)) {
        say("Clips that no actor plays",true);
        say("They may be made for this rig or for another one.");
        wxArrayString options;
        options.Add("Choose...");
        options.Add(gone.empty() ? "Change it too" : "For this rig: change it too");
        options.Add("Leave it as it is");
        auto* grid=table();
        for (const auto& clip : report.clips) if (clip.standing==AffectedClip::Unbound) {
            const auto old=how.unbound.find(clip.path);
            loose[clip.path]=addChoice(grid,options,old==how.unbound.end() ? 0 : old->second ? 1 : 2,text(label(clip.path)),"Change "+text(label(clip.path)),text(clip.path));
        }
    }
    say((own.empty() ? wxString() : "Only actors with this rig play "+listed(own)+", so "+(own.size()==1 ? "it changes" : "they change")+" too. ")+
        "Undo takes everything back at once.");

    body->SetSizer(stack);
    const auto least=stack->GetMinSize();
    body->SetMinSize({std::max(least.x,width)+dialog.FromDIP(24),std::min(least.y+space,dialog.FromDIP(460))});
    auto* layout=new wxBoxSizer(wxVERTICAL);
    layout->Add(body,1,wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,space);
    auto* accept=dialog.FindWindow(wxID_OK);
    accept->SetLabel(gone.empty() ? "Rename" : "Delete");
    // A node that only loses tracks in clips that stay as they are needs no answer.
    const auto matters=[&](const std::string& name) {
        return std::ranges::any_of(lost.at(name),[&](const auto* clip) { return clip->standing!=AffectedClip::Unbound || loose.at(clip->path)->GetSelection()!=2; });
    };
    const auto update=[&] {
        bool ready=true;
        for (const auto& [name,choice] : heirs) { choice->Enable(matters(name)); ready=ready && (!choice->IsEnabled() || choice->GetSelection()>0); }
        for (const auto& entry : copies) ready=ready && !entry.second->IsEmpty();
        for (const auto& entry : loose) ready=ready && entry.second->GetSelection()>0;
        accept->Enable(ready);
    };
    dialog.Bind(wxEVT_CHOICE,[&](wxCommandEvent& event) {
        // The first answer is a sensible start for the others, except for a node, which may have such tracks.
        const auto follow=[&](const std::map<std::string,wxChoice*>& all,int last) {
            if (!std::ranges::any_of(all,[&](const auto& entry) { return entry.second==event.GetEventObject(); }) || event.GetSelection()>last) return;
            for (const auto& entry : all) if (entry.second->GetSelection()==0) entry.second->SetSelection(event.GetSelection());
        };
        follow(heirs,1);
        follow(loose,2);
        update();
    });
    dialog.Bind(wxEVT_TEXT,[&](wxCommandEvent&) { update(); });
    update();
    dialog.SetSizerAndFit(layout);
    dialog.CentreOnParent();
    if (dialog.ShowModal()!=wxID_OK) return false;

    how.replace.clear(); how.discard.clear(); how.copies.clear(); how.unbound.clear();
    for (const auto& [name,choice] : heirs) if (matters(name)) {
        if (const int chosen=choice->GetSelection(); chosen==1) how.discard.insert(name);
        else if (chosen>1) how.replace[name]=stay[std::size_t(chosen-2)];
    }
    for (const auto& [path,box] : copies) how.copies[path]=path.substr(0,path.rfind('/')+1)+utf8(box->GetValue())+suffix(Kind::Clip);
    for (const auto& [path,choice] : loose) how.unbound[path]=choice->GetSelection()==1;
    return true;
}
} // namespace
bool commitRig(wxWindow* parent, Session& owner, const std::string& rig, const RigEdit& edit)
{
    const auto failed=[&](const schuimm::Error& error) { wxMessageBox(text(error.message),"Rig",wxOK | wxICON_WARNING,parent); return false; };
    // Nobody answers questions for an edit that cannot be done anyway.
    if (const auto good=edit.check(owner); !good) return failed(good.error());
    ClipResolution how;
    while (true) {
        const auto report=edit.affected(owner);
        const bool clear=report.conflicts.empty();
        if (clear && !report.unreadable.empty() && !how.ignoreUnreadable) {
            if (!acceptUnreadable(parent,"Keyframe Clips","nodes",report.unreadable)) return false;
            how.ignoreUnreadable=true;
        }
        const bool asks=clear && std::ranges::any_of(report.clips,[gone=edit.removed()](const auto& clip) {
            return clip.standing!=AffectedClip::Own || std::ranges::any_of(clip.tracks,[&](const auto& track) { return std::ranges::contains(gone,track.node); });
        });
        if (asks && !askClips(parent,owner,rig,edit,report,how)) return false;
        const auto done=edit.commit(owner,how);
        if (done) return true;
        failed(done.error());
        if (!asks) return false; // Otherwise another answer may do.
    }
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

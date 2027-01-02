// The native smoke test of the rig editor (DevKit --test-rig).
#include "ResourceDesk.h"
#include "RigDialogs.h"
#include "RigPanel.h"
#include "SmokeTools.h"
#include <wx/propgrid/propgrid.h>
#include <wx/vlbox.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using schuimm::json::Json;
namespace {
const std::string file="Art/Puppet.rig.json", sheetFile="Art/Body.sprites.json", clipFile="Art/Nod.clip.json", actorFile="Art/Puppet.actor.json";
// Answers every dialog and keeps what was asked.
struct Answers final : wxModalDialogHook {
    int answer=wxID_OK, seen=0;
    wxString title, message, suggested;
    std::vector<wxString> names; // One for each question, the last one for all that follow.
    int sprite=0;
    Answers() { Register(); }
    ~Answers() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        ++seen;
        title=dialog->GetTitle();
        if (auto* box=dynamic_cast<wxMessageDialog*>(dialog)) { message=box->GetMessage(); return answer==wxID_OK ? int(wxID_YES) : answer; }
        if (auto* entry=dynamic_cast<wxTextEntryDialog*>(dialog)) {
            suggested=entry->GetValue();
            if (names.empty()) return answer;
            entry->SetValue(names.front());
            if (names.size()>1) names.erase(names.begin());
            return answer;
        }
        if (title=="Replace Artwork" || title=="Add Artwork" || title=="Choose Artwork") {
            auto* list=dynamic_cast<wxVListBox*>(wxWindow::FindWindowByName("Artwork list",dialog));
            if (!list || int(list->GetItemCount())<=sprite) return wxID_CANCEL;
            list->SetSelection(sprite);
            wxCommandEvent event(wxEVT_LISTBOX,list->GetId());
            event.SetEventObject(list);
            list->GetEventHandler()->ProcessEvent(event);
            return dialog->FindWindow(wxID_OK)->IsEnabled() ? answer : wxID_CANCEL;
        }
        return answer;
    }
};
} // namespace

// Building a puppet with the commands, from an empty rig.
bool RigPanel::smoke(int& stage)
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Rig interaction failed at line %d, %s, %s\n%s\n",at,utf8(status_->GetLabel()).c_str(),primary_.c_str(),doc_->text.c_str());
        return false;
    };
    auto action=[&](const wxString& title) {
        const auto& list=actions_->commands();
        const auto found=std::ranges::find(list,title,&Command::label);
        if (found==list.end() || !found->enabled) return false;
        auto* button=actions_->button(std::size_t(found-list.begin()));
        wxCommandEvent click(wxEVT_BUTTON,button->GetId());
        click.SetEventObject(button);
        button->GetEventHandler()->ProcessEvent(click);
        return true;
    };
    auto undo=[&] { if (!owner_.undo()) return false; sync(false); return true; };
    auto redo=[&] { if (!owner_.redo()) return false; sync(false); return true; };
    auto name=[&] { const auto* node=view_.node(primary_); return node ? node->name : std::string{}; };
    auto pick=[&](std::initializer_list<const char*> names) {
        Indices nodes;
        for (const auto* wanted : names) if (const auto* node=view_.named(wanted)) nodes.insert(node->index);
        chooseNodes(nodes);
        return nodes.size()==names.size();
    };
    auto parentOf=[&](const char* of) {
        const auto* node=view_.named(of);
        return node && node->above ? view_.nodes[std::size_t(*node->above)].name : std::string{};
    };
    if (view_.incomplete.empty() || hint_->GetLabelText()!=text(view_.incomplete)) return failure(__LINE__);
    Answers answers;
    // The first node is called root, and every name has a suggestion.
    if (!action("Add Root Node...") || answers.suggested!="root" || name()!="root") return failure(__LINE__);
    answers.names={"torso"};
    if (!action("Add Child Node...") || answers.suggested!="node" || name()!="torso" || parentOf("torso")!="root") return failure(__LINE__);
    // A name that cannot be used is asked again.
    answers.names={"torso","2nd","head"};
    const int asked=answers.seen;
    if (!action("Add Child Node...") || answers.seen!=asked+5 || name()!="head" || parentOf("head")!="torso") return failure(__LINE__);
    answers.names={"hat"};
    if (!action("Add Child Node...") || view_.nodes.size()!=4) return failure(__LINE__);
    // Undo and redo bring the selection back.
    if (!undo() || name()!="head" || !undo() || name()!="torso" || !redo() || name()!="head" || !redo() || name()!="hat") return failure(__LINE__);
    // Artwork for several nodes at once.
    if (!pick({"torso","head"}) || !action("Choose Artwork...") || view_.aliases.size()!=1 || !view_.named("head")->drawing ||
        view_.named("hat")->artwork || chosen().size()!=2) return failure(__LINE__);
    if (!action("Remove Artwork") || view_.named("torso")->artwork || !undo() || !view_.named("torso")->drawing || chosen().size()!=2) return failure(__LINE__);
    // Copies, with and without what is attached to them.
    if (!pick({"head"}) || !action("Duplicate") || name()!="head_2" || parentOf("head_2")!="torso" || view_.nodes.size()!=5) return failure(__LINE__);
    if (!pick({"head"}) || !action("Duplicate Branch") || chosen().size()!=2 || parentOf("hat_2")!="head_3" || view_.nodes.size()!=7) return failure(__LINE__);
    if (!undo() || !undo() || name()!="head" || view_.nodes.size()!=4) return failure(__LINE__);
    // Children are never deleted or left behind without asking.
    const auto text=doc_->text;
    answers.answer=wxID_CANCEL;
    if (!pick({"torso"}) || !action("Delete...") || answers.title!="Delete Node" || !answers.message.Contains("2 nodes") || doc_->text!=text || name()!="torso")
        return failure(__LINE__);
    answers.answer=wxID_NO;
    if (!action("Delete...") || view_.nodes.size()!=3 || parentOf("head")!="root" || name()!="root" || !undo() || name()!="torso") return failure(__LINE__);
    answers.answer=wxID_YES;
    if (!action("Delete...") || view_.nodes.size()!=1 || name()!="root" || !undo() || doc_->text!=text) return failure(__LINE__);
    const int before=answers.seen;
    answers.answer=wxID_OK;
    if (!pick({"hat"}) || !action("Delete...") || answers.seen!=before || name()!="head" || !undo() || name()!="hat") return failure(__LINE__);
    // The selection follows a name when other nodes go.
    auto other=roomSource(doc_->text);
    other["nodes"].erase(0);
    other["nodes"][0].erase("parent");
    if (!pick({"head"}) || !owner_.edit(doc_->path,other.dump(2))) return failure(__LINE__);
    sync(false);
    if (name()!="head" || primary_!="/nodes/1" || !undo() || name()!="head") return failure(__LINE__);
    // Spritesheets.
    choose({"/spritesheets/Body"});
    answers.names={"body"};
    if (!action("Rename...") || primary_!="/spritesheets/body" || view_.named("head")->alias!="body") return failure(__LINE__);
    if (!action("Remove...") || answers.title!="Remove Spritesheet" || !answers.message.Contains("2 nodes") || view_.aliases.size()!=1) return failure(__LINE__);
    if (!treeKey(WXK_F2,false) || !selectAll() || chosen().size()!=4 || !actions_->reachable()) return failure(__LINE__);
    if (!decodeRigSource(owner_,doc_->path,doc_->text)) return failure(__LINE__);
    ++stage;
    return true;
}

bool ResourceDesk::rigSmoke(int& stage, bool& done)
{
    const Unexpected guard;
    auto fail=[&](int at) { std::fprintf(stderr,"Rig desk failed at line %d\n",at); return false; };
    auto* page=active();
    auto* panel=page ? dynamic_cast<RigPanel*>(page->visual) : nullptr;
    auto refresh=[&] { update(); updateTree(); };
    auto read=[&](const std::string& name) { return roomSource(session_->source(name)); };
    auto row=[&](const std::string& key) {
        if (!project_.rows.contains({file,key})) return false;
        choose(project_,project_.rows.at({file,key}));
        return page->visual->nodeKey()==key;
    };
    auto set=[&](const char* name, const wxVariant& value) {
        const bool changed=fields_->GetPropertyByName(name) && fields_->ChangePropertyValue(name,value);
        inspect();
        return changed;
    };
    auto option=[&](const char* name, const wxString& label) {
        const auto* field=fields_->GetPropertyByName(name);
        return field ? wxVariant(long(field->GetChoices().Index(label))) : wxVariant(-1L);
    };
    auto label=[&](const std::string& key) { return project_.tree->GetItemText(project_.rows.at({file,key})); };
    if (stage==0) {
        if (!session_->folder("Art") || !writeImage(session_->absolute("Art/Body.png"),32,16,200) || !session_->refresh()) return fail(__LINE__);
        if (!session_->create(sheetFile,R"({"version":1,"pages":{"a":"Art/Body.png"},"grids":[{"page":"a","origin":[0,0],"cell_size":[16,16],
                "columns":2,"rows":1,"pivot":[8,16],"names":["body","face"]}]})",false)) return fail(__LINE__);
        {
            // New Resource offers a first node, which may wait.
            Answers answers;
            answers.answer=wxID_YES;
            const auto first=createRig(this);
            if (!first || roomSource(*first)["nodes"].size()!=1) return fail(__LINE__);
            answers.answer=wxID_CANCEL;
            if (createRig(this)) return fail(__LINE__);
            answers.answer=wxID_NO;
            const auto empty=createRig(this);
            if (!empty || !roomSource(*empty)["nodes"].empty() || !session_->create(file,*empty,false)) return fail(__LINE__);
        }
        update();
        page=show(file);
        panel=page ? dynamic_cast<RigPanel*>(page->visual) : nullptr;
        if (!panel || !page->designing() || page->doc->modified()) return fail(__LINE__);
        visualSelection();
        if (!fields_->IsShown() || !fields_->GetPropertyByName("incomplete")) return fail(__LINE__);
        // Unfinished is not the same as wrong.
        const auto notes=panel->diagnostics();
        if (notes.size()!=1 || notes.front().severity!=Severity::Info) return fail(__LINE__);
        // It can be saved, closed and opened again like this.
        if (!session_->saveAll() || !closePages(true)) return fail(__LINE__);
        refresh();
        if (!project_.rows.contains({file,""}) || !project_.rows.contains({file,"/nodes"})) return fail(__LINE__);
        page=show(file);
        panel=page ? dynamic_cast<RigPanel*>(page->visual) : nullptr;
        if (!panel || !panel->smoke(stage) || stage!=1 || !session_->saveAll()) return fail(__LINE__);
        refresh();
        // 0 root, 1 torso, 2 head, 3 hat: the rows are the hierarchy.
        auto above=[&](const char* key) { return project_.tree->GetItemParent(project_.rows.at({file,key})); };
        for (const char* key : {"/spritesheets","/spritesheets/body","/nodes","/nodes/3"}) if (!project_.rows.contains({file,key})) return fail(__LINE__);
        if (above("/nodes/0")!=project_.rows.at({file,"/nodes"}) || above("/nodes/1")!=project_.rows.at({file,"/nodes/0"}) ||
            above("/nodes/3")!=project_.rows.at({file,"/nodes/2"}) || label("/nodes/3")!="hat") return fail(__LINE__);
        return true;
    }
    if (!panel) return fail(__LINE__);
    if (stage==1) {
        // Properties show the defaults and write only what changes.
        const auto text=page->doc->text;
        if (!row("/nodes/2")) return fail(__LINE__);
        for (const auto* name : {"x","y","rotation","scale_x","scale_y","opacity","tint","draw_order"})
            if (!fields_->GetPropertyByName(name) || !fields_->GetPropertyValueAsString(name).IsEmpty() ||
                fields_->GetPropertyByName(name)->GetAttribute(wxPG_ATTR_HINT).GetString().IsEmpty()) return fail(__LINE__);
        if (page->doc->text!=text) return fail(__LINE__);
        struct Edit { const char* name; wxVariant value; const char* property; Json expected; };
        for (const auto& [name,value,property,expected] : {
                Edit{"x",wxVariant("-8"),"position",{-8,0}},Edit{"y",wxVariant("2.5"),"position",{-8,2.5}},Edit{"rotation",wxVariant("-450"),"rotation",-450},
                Edit{"scale_y",wxVariant("0"),"scale",{1,0}},Edit{"scale_x",wxVariant("-2"),"scale",{-2,0}},Edit{"opacity",wxVariant("0.5"),"opacity",.5},
                Edit{"tint",wxVariant("#FF8000"),"tint","#FF8000"},Edit{"draw_order",wxVariant("-3"),"draw_order",-3},
                Edit{"visible",option("visible","No"),"visible",false},Edit{"flip_x",option("flip_x","Yes"),"flip_x",true}}) {
            if (!set(name,value) || read(file)["nodes"][2][property]!=expected) { std::fprintf(stderr,"%s\n",name); return fail(__LINE__); }
            refresh();
        }
        // Without a value it has the default again, and nothing stays behind.
        for (const auto* name : {"x","y","scale_x","scale_y","rotation","opacity","tint","draw_order"}) { if (!set(name,wxVariant(""))) return fail(__LINE__); refresh(); }
        for (const auto* name : {"visible","flip_x"}) { if (!set(name,wxVariant(0L))) return fail(__LINE__); refresh(); }
        if (read(file)!=roomSource(text)) return fail(__LINE__);
        {
            Answers answers;
            const auto now=page->doc->text;
            for (const auto& [name,value] : {std::pair{"opacity","2"},std::pair{"x","left"},std::pair{"draw_order","1.5"},std::pair{"name","torso"},std::pair{"tint","red"}}) {
                const int asked=answers.seen;
                set(name,wxVariant(value));
                if (answers.seen!=asked+1 || page->doc->text!=now) { std::fprintf(stderr,"%s\n",name); return fail(__LINE__); }
                refresh();
            }
        }
        // A parent, but never one that is attached to the node itself.
        if (fields_->GetPropertyByName("parent")->GetChoices().Index("hat")!=wxNOT_FOUND || !set("parent",option("parent","root")) ||
            read(file)["nodes"][2]["parent"]!="root") return fail(__LINE__);
        refresh();
        if (project_.tree->GetItemParent(project_.rows.at({file,"/nodes/2"}))!=project_.rows.at({file,"/nodes/0"}) || !set("parent",wxVariant(0L)) ||
            read(file)["nodes"][2].contains("parent")) return fail(__LINE__);
        refresh();
        if (!set("sprite",option("sprite","face")) || read(file)["nodes"][2]["sprite"]["sprite"]!="face" || !session_->undo() || !session_->undo() || !session_->undo())
            return fail(__LINE__);
        refresh();
        // Several nodes show what they share.
        if (!row("/nodes/1") || !set("x",wxVariant("5"))) return fail(__LINE__);
        refresh();
        if (!row("/nodes/2")) return fail(__LINE__);
        panel->select("/nodes/1",true);
        visualSelection();
        if (panel->selected().size()!=2 || fields_->GetPropertyByName("name") || !fields_->GetPropertyValueAsString("x").IsEmpty() ||
            fields_->GetPropertyByName("x")->GetAttribute(wxPG_ATTR_HINT).GetString()!="Mixed" || !set("y",wxVariant("7")) ||
            read(file)["nodes"][1]["position"]!=Json::array({5,7}) || read(file)["nodes"][2]["position"]!=Json::array({0,7}) || panel->selected().size()!=2)
            return fail(__LINE__);
        refresh();
        ++stage;
        return true;
    }
    if (stage==2) {
        // A name reaches the clip that animates the node. A node that is animated cannot just go.
        const auto clip=roomSource(R"({"version":1,"fps":12,"length":6,"loop":true,"tracks":[{"node":"head","property":"rotation","keys":[{"frame":0,"value":0},{"frame":3,"value":20}]}]})");
        const Json actor{{"version",1},{"id","puppet"},{"rig",file},{"animations",{{"idle",{{"any",{{"clip",clipFile}}}}}}},{"default_animation","idle"}};
        if (!session_->create(clipFile,clip.dump(2),false) || !session_->create(actorFile,actor.dump(2),false)) return fail(__LINE__);
        refresh();
        page=show(file);
        if (!row("/nodes/2") || !set("name",wxVariant("skull"))) return fail(__LINE__);
        refresh();
        if (read(clipFile)["tracks"][0]["node"]!="skull" || read(file)["nodes"][3]["parent"]!="skull" || !session_->undo()) return fail(__LINE__);
        refresh();
        if (read(clipFile)["tracks"][0]["node"]!="head" || read(file)["nodes"][2]["name"]!="head") return fail(__LINE__);
        page=show(file);
        {
            Answers answers;
            answers.answer=wxID_YES;
            const auto text=page->doc->text;
            if (!row("/nodes/2") || !page->visual->treeKey(WXK_DELETE,false) || !answers.message.Contains(clipFile) || page->doc->text!=text) return fail(__LINE__);
        }
        // An open branch stays open when the nodes before it go.
        project_.expanded.insert({file,"/nodes/2"});
        auto next=read(file);
        const auto whole=next.dump(2);
        next["nodes"][1]["parent"]="skeleton";
        next["nodes"].erase(0);
        if (!session_->edit(file,next.dump(2))) return fail(__LINE__);
        refresh();
        if (!project_.expanded.contains({file,"/nodes/1"}) || project_.expanded.contains({file,"/nodes/2"}) ||
            label("/nodes/0")!="torso (needs repair)") return fail(__LINE__);
        // What is wrong shows as it is written, has a place in Problems and can be repaired in any order.
        next=read(file);
        next["nodes"][0]["position"]=Json::array({"left",3});
        next["nodes"][1]["parent"]="hat"; // A cycle.
        if (!session_->edit(file,next.dump(2))) return fail(__LINE__);
        refresh();
        if (!row("/nodes/0") || fields_->GetPropertyValueAsString("x")!="left" || fields_->GetPropertyValueAsString("y")!="3" ||
            !fields_->GetPropertyByName("problem")) return fail(__LINE__);
        const auto problem=std::ranges::find(displayed_,std::string("/nodes/2"),&Problem::pointer);
        if (problem==displayed_.end() || !jumpTo(Problem(*problem)) || panel->primary()!="/nodes/2") return fail(__LINE__);
        if (!row("/nodes/0") || !set("x",wxVariant("1")) || read(file)["nodes"][0]["position"]!=Json::array({1,3})) return fail(__LINE__);
        refresh();
        if (!row("/nodes/1") || !set("parent",option("parent","torso"))) return fail(__LINE__);
        refresh();
        if (!row("/nodes/0") || !set("parent",wxVariant(0L))) return fail(__LINE__);
        refresh();
        if (!panel->diagnostics().empty() || !session_->edit(file,whole)) return fail(__LINE__);
        refresh();
        // Modes share one document, and what is saved opens again.
        page->showSource(true);
        if (page->designing() || !page->editor()->GetText().Contains("torso")) return fail(__LINE__);
        page->design();
        if (!session_->saveAll() || session_->severity(file)==Severity::Error) return fail(__LINE__);
        const auto saved=session_->source(file);
        if (!closePages(true)) return fail(__LINE__);
        refresh();
        choose(project_,project_.rows.at({file,"/nodes/3"}));
        page=active();
        if (!page || !page->designing() || page->doc->path!=file || page->doc->text!=saved || page->visual->primary()!="/nodes/3" ||
            page->doc->modified()) return fail(__LINE__);
        // On the rows of a rig, Delete never reaches the file.
        choose(project_,project_.rows.at({file,"/nodes"}));
        if (page->visual->treeKey(WXK_DELETE,false) || fileKey(WXK_DELETE) || !session_->index().contains(file) || !closePages(true)) return fail(__LINE__);
        ++stage;
    }
    for (const auto* name : {actorFile.c_str(),clipFile.c_str(),file.c_str(),sheetFile.c_str(),"Art/Body.png","Art"})
        if (auto removed=fs::remove(session_->absolute(name)); !removed) return fail(__LINE__);
    done=true;
    return true;
}
} // namespace kit

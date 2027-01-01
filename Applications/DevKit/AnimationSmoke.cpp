// The native smoke test of the sprite animation editor (DevKit --test-animation).
#include "AnimationPanel.h"
#include "AnimationDialogs.h"
#include "ResourceDesk.h"
#include "SmokeTools.h"
#include <wx/choice.h>
#include <wx/propgrid/propgrid.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using schuimm::json::Json;
namespace {
const std::string file="Art/Hero.anim.json", bodySheet="Art/Body.sprites.json", faceSheet="Art/Face.sprites.json";
const std::string startRoom="Rooms/Start.room.json";
// Answers every dialog and keeps what was asked.
struct Answers final : wxModalDialogHook {
    int answer=wxID_OK, seen=0;
    wxString title, message, name, fps;
    bool usable=true; // Whether the dialog could be confirmed.
    Answers() { Register(); }
    ~Answers() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        ++seen;
        title=dialog->GetTitle();
        if (auto* box=dynamic_cast<wxMessageDialog*>(dialog)) message=box->GetMessage();
        if (auto* entry=dynamic_cast<wxTextEntryDialog*>(dialog)) { entry->SetValue(name); return answer; }
        if (title=="New Clip") {
            std::vector<wxTextCtrl*> fields;
            for (auto* child : dialog->GetChildren()) if (auto* field=dynamic_cast<wxTextCtrl*>(child)) fields.push_back(field);
            if (!name.empty()) fields.at(0)->SetValue(name);
            if (!fps.empty()) fields.at(1)->SetValue(fps);
            usable=dialog->FindWindow(wxID_OK)->IsEnabled();
            return usable ? answer : wxID_CANCEL;
        }
        if (title=="Clips in Use") {
            std::vector<wxWindow*> open{dialog};
            while (!open.empty()) {
                auto* window=open.back();
                open.pop_back();
                if (auto* choice=dynamic_cast<wxChoice*>(window)) choice->SetSelection(1);
                for (auto* child : window->GetChildren()) open.push_back(child);
            }
        }
        return answer==wxID_OK && dynamic_cast<wxMessageDialog*>(dialog) ? wxID_YES : answer;
    }
};
} // namespace

bool AnimationPanel::smoke(int& stage)
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Animation interaction failed at line %d, %s, %s\n%s\n",at,utf8(status_->GetLabel()).c_str(),
                     primary().c_str(),doc_->text.c_str());
        return false;
    };
    if (failed_) return failure(__LINE__);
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
    auto undo=[&] {
        if (!owner_.undo()) return false;
        sync(false);
        return true;
    };
    if (stage==0) {
        // Clips before any artwork. A name that exists or an FPS out of range cannot be confirmed.
        Answers answers;
        answers.name="walk";
        answers.fps="13";
        if (!action("Add Clip...") || primary()!="/clips/walk" || clip_!="walk") return failure(__LINE__);
        const auto text=doc_->text;
        if (!action("Add Clip...") || answers.usable || doc_->text!=text) return failure(__LINE__);
        answers.name="idle";
        answers.fps="241";
        if (!action("Add Clip...") || answers.usable) return failure(__LINE__);
        answers.fps="240";
        if (!action("Add Clip...") || !answers.usable || view_.clips.size()!=2 || view_.clip("idle")->fps!=240) return failure(__LINE__);
        // The same spritesheet twice only on request, always with a new name.
        addSheet(bodySheet);
        if (primary()!="/spritesheets/Body" || view_.aliases.size()!=1) return failure(__LINE__);
        answers.answer=wxID_NO;
        choose({"/clips/walk"});
        addSheet(bodySheet);
        if (view_.aliases.size()!=1 || primary()!="/spritesheets/Body" || clip_!="walk") return failure(__LINE__);
        answers.answer=wxID_OK;
        addSheet(bodySheet);
        addSheet(faceSheet);
        if (view_.aliases.size()!=3 || primary()!="/spritesheets/Face" || !alias("/spritesheets/Body_2")) return failure(__LINE__);
        answers.name="body";
        choose({"/spritesheets/Body_2"});
        const int asked=answers.seen;
        if (!action("Remove...") || answers.seen!=asked || view_.aliases.size()!=2) return failure(__LINE__);
        choose({"/spritesheets/Body"});
        if (!action("Rename...") || primary()!="/spritesheets/body") return failure(__LINE__);
        if (!undo() || primary()!="/spritesheets/Body" || !owner_.redo()) return failure(__LINE__);
        sync(false);
        if (primary()!="/spritesheets/body") return failure(__LINE__);
        ++stage;
        return true;
    }
    verifyCanvasFrame(*canvas_);
    if (stage==2) {
        if (clip_!="walk") { choose({"/clips/walk"}); return true; }
        if (drawn_!="Art/Body.png") return true;
        // The view only navigates: no edit, and the drawing stays on its pivot.
        const auto text=doc_->text;
        auto event=[&](wxEventType type, int x) {
            wxMouseEvent e(type);
            e.SetPosition({canvas_->GetClientSize().x/2+x,canvas_->GetClientSize().y/2});
            return e;
        };
        const auto before=camera_.center;
        auto press=event(wxEVT_LEFT_DOWN,0);
        down(press);
        auto move=event(wxEVT_MOTION,20);
        motion(move);
        if (!panning_ || camera_.center==before || fit_) return failure(__LINE__);
        cancel();
        fit_=true;
        fitView();
        if (camera_.center!=before || doc_->text!=text || !actions_->reachable()) return failure(__LINE__);
        // A used spritesheet needs another one in its place, with the same sprites.
        Answers answers;
        choose({"/spritesheets/body"});
        if (!action("Remove...") || answers.title!="Animation" || !answers.message.Contains("walk_1") || doc_->text!=text) return failure(__LINE__);
        choose({"/clips/walk"});
        if (!action("Duplicate") || primary()!="/clips/walk_2" || clip_!="walk_2" || view_.clip("walk_2")->length!=3) return failure(__LINE__);
        if (!undo() || clip_=="walk_2" || doc_->text!=text) return failure(__LINE__);
        choose({"/clips/walk"});
        ++stage;
    }
    return true;
}

bool ResourceDesk::animationSmoke(int& stage, bool& done)
{
    const Unexpected guard;
    auto fail=[&](int at) { std::fprintf(stderr,"Animation desk failed at line %d\n",at); return false; };
    auto* page=active();
    auto* panel=page ? dynamic_cast<AnimationPanel*>(page->visual) : nullptr;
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
    if (stage==0) {
        if (!session_->folder("Art") || !writeImage(session_->absolute("Art/Body.png"),32,16,200) ||
            !writeImage(session_->absolute("Art/Face.png"),16,16,60) || !session_->refresh()) return fail(__LINE__);
        if (!session_->create(bodySheet,R"({"version":1,"pages":{"a":"Art/Body.png"},"grids":[{"page":"a","origin":[0,0],"cell_size":[16,16],
                "columns":2,"rows":1,"pivot":[8,16],"names":["walk_1","walk_2"]}]})",false) ||
            !session_->create(faceSheet,R"({"version":1,"pages":{"a":"Art/Face.png"},"sprites":{"smile":{"page":"a","source":[0,0,8,8]}}})",false))
            return fail(__LINE__);
        {
            // New Resource asks for a first clip, which may wait.
            Answers answers;
            answers.name="idle";
            const auto first=createAnimation(this);
            if (!first || !roomSource(*first)["clips"].contains("idle")) return fail(__LINE__);
            answers.answer=wxID_NO;
            const auto empty=createAnimation(this);
            if (!empty || !roomSource(*empty)["clips"].empty() || !session_->create(file,*empty,false)) return fail(__LINE__);
        }
        update();
        page=show(file);
        panel=page ? dynamic_cast<AnimationPanel*>(page->visual) : nullptr;
        if (!panel || !page->designing() || page->doc->modified()) return fail(__LINE__);
        visualSelection();
        if (!fields_->IsShown() || !fields_->GetPropertyByName("incomplete")) return fail(__LINE__);
        if (!panel->smoke(stage) || stage!=1 || !session_->saveAll()) return fail(__LINE__);
        // Unfinished clips are saved and stay listed when the resource is closed.
        if (!closePages(true)) return fail(__LINE__);
        refresh();
        for (const char* key : {"","/clips/idle","/clips/walk","/spritesheets","/spritesheets/body"})
            if (!project_.rows.contains({file,key})) return fail(__LINE__);
        return true;
    }
    if (stage==1) {
        // Selecting a clip row opens the resource with that clip. Frames still come from JSON here.
        choose(project_,project_.rows.at({file,"/clips/walk"}));
        page=active();
        panel=page ? dynamic_cast<AnimationPanel*>(page->visual) : nullptr;
        if (!panel || !page->designing() || page->doc->path!=file || panel->primary()!="/clips/walk") return fail(__LINE__);
        auto next=read(file);
        next["clips"]["walk"]["frames"]={{{"sheet","body"},{"sprite","walk_1"},{"hold",2}},{{"sheet","body"},{"sprite","walk_2"}}};
        next["clips"]["walk"]["events"]={{{"frame",2},{"event","step"}}};
        next["clips"]["idle"]["frames"]={{{"sheet","Face"},{"sprite","smile"}}};
        if (!session_->edit(file,next.dump(2)) || !session_->open(startRoom)) return fail(__LINE__);
        auto room=read(startRoom);
        room["objects"]=Json::array({Json{{"id","walker"},{"animation_resources",{{"main",file}}},
            {"animations",{{"go",{{"resource","main"},{"clip","walk"}}}}},{"default_animation","go"},{"position",{8,8}}}});
        if (!session_->edit(startRoom,room.dump(2)) || !session_->saveAll()) return fail(__LINE__);
        refresh();
        if (panel->primary()!="/clips/walk") return fail(__LINE__);
        ++stage;
        return true;
    }
    if (!panel && stage<5) return fail(__LINE__);
    if (stage==2) return panel->smoke(stage);
    if (stage==3) {
        // Properties. A change of FPS leaves every frame number alone.
        refresh();
        const auto before=read(file)["clips"]["walk"];
        if (!row("/clips/walk") || !set("fps",wxVariant("24"))) return fail(__LINE__);
        auto expected=before;
        expected["fps"]=24;
        if (read(file)["clips"]["walk"]!=expected) return fail(__LINE__);
        refresh();
        const auto index=fields_->GetPropertyByName("loop")->GetChoices().Index("No");
        if (!row("/clips/walk") || !set("loop",wxVariant(long(index))) || read(file)["clips"]["walk"]["loop"]!=false) return fail(__LINE__);
        refresh();
        {
            Answers answers;
            const auto text=page->doc->text;
            set("fps",wxVariant("0"));
            if (!answers.seen || page->doc->text!=text) return fail(__LINE__);
        }
        refresh();
        // A rename reaches the room, as one undo step.
        if (!row("/clips/walk") || !set("name",wxVariant("stride"))) return fail(__LINE__);
        refresh();
        auto played=[&] { return read(startRoom)["objects"][0]["animations"]["go"]["clip"].get<std::string>(); };
        if (played()!="stride" || panel->nodeKey()!="/clips/stride" || !session_->undo()) return fail(__LINE__);
        refresh();
        if (played()!="walk" || panel->nodeKey()!="/clips/walk" || !session_->redo()) return fail(__LINE__);
        refresh();
        page=show(file);
        {
            // A used clip asks for a replacement. Cancel changes nothing.
            const auto text=page->doc->text;
            Answers answers;
            answers.answer=wxID_CANCEL;
            if (!row("/clips/stride") || !page->visual->treeKey(WXK_DELETE,false) || answers.title!="Clips in Use" || page->doc->text!=text)
                return fail(__LINE__);
            answers.answer=wxID_OK;
            if (!page->visual->treeKey(WXK_DELETE,false) || played()!="idle" || read(file)["clips"].contains("stride") || !session_->undo())
                return fail(__LINE__);
        }
        refresh();
        page=show(file);
        // Modes share one document.
        page->showSource(true);
        if (page->designing() || !page->editor()->GetText().Contains("stride")) return fail(__LINE__);
        auto broken=read(file);
        broken["clips"]["stride"]["fps"]="fast";
        broken["spritesheets"]["Face"]="Art/Lost.sprites.json";
        if (!session_->edit(file,broken.dump(2))) return fail(__LINE__);
        refresh();
        page->design();
        // Broken values are shown as they are written, and repaired in any order.
        if (!row("/clips/stride") || fields_->GetPropertyValueAsString("fps")!="fast" || !set("fps",wxVariant("10")) ||
            read(file)["clips"]["stride"]["fps"]!=10) return fail(__LINE__);
        refresh();
        const auto sheet=fields_->GetPropertyByName("sheet");
        if (sheet || !row("/spritesheets/Face") || !fields_->GetPropertyByName("problem")) return fail(__LINE__);
        if (!set("sheet",wxVariant(long(fields_->GetPropertyByName("sheet")->GetChoices().Index(text(faceSheet)))))) return fail(__LINE__);
        refresh();
        if (read(file)["spritesheets"]["Face"]!=faceSheet || !panel->diagnostics().empty() || !session_->saveAll()) return fail(__LINE__);
        if (!command(BuildGame)) return fail(__LINE__);
        ++stage;
        return true;
    }
    if (stage==4) {
        if (build_->active()) return true;
        if (build_->state()!=State::Succeeded || !build_->clean()) {
            std::fprintf(stderr,"%s\n",utf8(output_->GetValue()).c_str());
            return fail(__LINE__);
        }
        const auto saved=session_->source(file);
        if (!closePages(true)) return fail(__LINE__);
        page=show(file);
        if (!page || !page->designing() || page->doc->text!=saved || page->doc->modified() || !closePages(true)) return fail(__LINE__);
        ++stage;
    }
    for (const auto* name : {"Art/Body.png","Art/Face.png",bodySheet.c_str(),faceSheet.c_str(),file.c_str(),"Art"})
        if (auto removed=fs::remove(session_->absolute(name)); !removed) return fail(__LINE__);
    done=true;
    return true;
}
} // namespace kit

// The native smoke test of the sprite animation editor (DevKit --test-animation).
#include "AnimationPanel.h"
#include "AnimationDialogs.h"
#include "ResourceDesk.h"
#include "SmokeTools.h"
#include <wx/choice.h>
#include <wx/propgrid/propgrid.h>
#include <wx/vlbox.h>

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
    std::vector<int> rows; // To select in the artwork dialog.
    wxString source, hold;
    std::size_t listed=0;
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
        if (title=="Add Artwork" || title=="Replace Artwork") {
            auto send=[](wxWindow* window,wxEventType type) {
                wxCommandEvent event(type,window->GetId());
                event.SetEventObject(window);
                window->GetEventHandler()->ProcessEvent(event);
            };
            auto* from=dynamic_cast<wxChoice*>(wxWindow::FindWindowByName("From",dialog));
            if (!source.empty() && from->SetStringSelection(source)) send(from,wxEVT_CHOICE);
            source=from->GetStringSelection();
            auto* list=dynamic_cast<wxVListBox*>(wxWindow::FindWindowByName("Artwork list",dialog));
            listed=list->GetItemCount();
            for (int i : rows) if (list->HasMultipleSelection()) list->Select(std::size_t(i)); else list->SetSelection(i);
            send(list,wxEVT_LISTBOX);
            if (!hold.empty()) dynamic_cast<wxTextCtrl*>(wxWindow::FindWindowByName("Hold",dialog))->SetValue(hold);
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
        if (drag_!=Drag::Pan || camera_.center==before || fit_) return failure(__LINE__);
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
        if (!smokeExposures()) return false;
        choose({"/clips/walk"});
        ++stage;
    }
    return true;
}

// Exposures of a clip of its own, with every step undone at the end.
bool AnimationPanel::smokeExposures()
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Exposure interaction failed at line %d, %s, %s\n%s\n",at,utf8(status_->GetLabel()).c_str(),
                     primary().c_str(),doc_->text.c_str());
        return false;
    };
    auto run=[&](const wxString& title) {
        for (const auto& command : commands()) if (command.label==title) { if (command.enabled) command.run(); return command.enabled; }
        return false;
    };
    auto undo=[&] {
        if (!owner_.undo()) return false;
        sync(false);
        return true;
    };
    // The clip in short: every drawing with its hold.
    auto now=[&] {
        std::string out;
        for (const auto& e : clip()->exposures) out+=(out.empty() ? "" : " ")+e.title()+":"+std::to_string(e.hold);
        return out;
    };
    auto picked=[&](Indices wanted) { return chosen()==wanted; };
    auto lane=[&](wxEventType type,wxPoint at,bool shift=false,bool command=false) {
        wxMouseEvent e(type);
        e.SetPosition(at);
        e.SetShiftDown(shift);
        e.SetControlDown(command);
        e.SetEventObject(lane_);
        lane_->GetEventHandler()->ProcessEvent(e);
    };
    auto click=[&](int i,bool shift=false,bool command=false) {
        const auto at=lane_->centre(i);
        lane(wxEVT_LEFT_DOWN,at,shift,command);
        lane(wxEVT_LEFT_UP,at,shift,command);
    };
    auto drag=[&](wxPoint from,wxPoint to) {
        lane(wxEVT_LEFT_DOWN,from);
        lane(wxEVT_MOTION,to);
        lane(wxEVT_LEFT_UP,to);
    };
    auto press=[&](int code,bool shift=false,bool alt=false) {
        wxKeyEvent e(wxEVT_KEY_DOWN);
        e.m_keyCode=code;
        e.SetShiftDown(shift);
        e.SetAltDown(alt);
        key(e);
    };
    const auto original=doc_->text;
    Answers answers;
    answers.name="drawn";
    answers.fps="12";
    addClip();
    if (clip_!="drawn" || !clip()->exposures.empty()) return failure(__LINE__);
    // Sprites of a spritesheet in its order, whatever order they were selected in.
    answers.source=text(bodySheet);
    answers.rows={1,0};
    answers.hold="2";
    if (!run("Add Artwork...") || !answers.usable || answers.listed!=2 || now()!="walk_1:2 walk_2:2" || !picked({0,1})) return failure(__LINE__);
    // An impossible hold cannot be confirmed, and nothing selected neither.
    const auto before=doc_->text;
    answers.hold="0";
    run("Add Artwork...");
    if (answers.usable || doc_->text!=before) return failure(__LINE__);
    answers.hold="";
    answers.rows={};
    run("Add Artwork...");
    if (answers.usable || doc_->text!=before) return failure(__LINE__);
    // An image joins them behind the selection, with its pivot at the feet.
    choose(keysOf({0}));
    answers.source="PNG images";
    answers.rows={0};
    if (!run("Add Artwork...") || now()!="walk_1:2 Body.png:1 walk_2:2" || !picked({1}) || clip()->exposures[1].pivot!=Vec2{16,16}) return failure(__LINE__);
    // Clicks select one, a range and single ones more.
    click(0);
    if (!picked({0}) || frame_!=1) return failure(__LINE__);
    click(2,true);
    if (!picked({0,1,2})) return failure(__LINE__);
    click(1,false,true);
    if (!picked({0,2})) return failure(__LINE__);
    click(2);
    if (!picked({2}) || frame_!=4) return failure(__LINE__);
    // Dragging a block moves it and dragging its end changes its hold, each as one undo step.
    lane(wxEVT_LEFT_DOWN,lane_->centre(2));
    lane(wxEVT_MOTION,lane_->centre(0)-wxPoint(4,0));
    if (!lane_->dragging()) return failure(__LINE__);
    const auto dragged=doc_->text;
    press(WXK_ESCAPE);
    cancel();
    if (lane_->dragging() || doc_->text!=dragged) return failure(__LINE__);
    click(2);
    drag(lane_->centre(2),lane_->centre(0)-wxPoint(4,0));
    if (now()!="walk_2:2 walk_1:2 Body.png:1" || !picked({0}) || !undo() || now()!="walk_1:2 Body.png:1 walk_2:2") return failure(__LINE__);
    const int step=lane_->edge(0).x/2;
    drag(lane_->edge(0),lane_->edge(0)+wxPoint(3*step,0));
    if (now()!="walk_1:5 Body.png:1 walk_2:2" || !picked({0}) || !undo() || now()!="walk_1:2 Body.png:1 walk_2:2") return failure(__LINE__);
    drag(lane_->edge(0),lane_->edge(0)-wxPoint(9*step,0));
    if (now()!="walk_1:1 Body.png:1 walk_2:2" || !undo()) return failure(__LINE__);
    // The keyboard.
    choose(keysOf({0}));
    press(WXK_RIGHT);
    if (!picked({1})) return failure(__LINE__);
    press(WXK_RIGHT,true);
    if (!picked({1,2})) return failure(__LINE__);
    press(WXK_LEFT,false,true);
    if (now()!="Body.png:1 walk_2:2 walk_1:2" || !picked({0,1}) || !undo()) return failure(__LINE__);
    // Split at the timeline frame that was clicked, duplicate and remove.
    choose(keysOf({0}));
    frame_=0;
    if (run("Split")) return failure(__LINE__);
    click(0);
    if (!run("Split") || now()!="walk_1:1 walk_1:1 Body.png:1 walk_2:2" || !picked({0,1})) return failure(__LINE__);
    if (!run("Duplicate") || now()!="walk_1:1 walk_1:1 walk_1:1 walk_1:1 Body.png:1 walk_2:2" || !picked({2,3})) return failure(__LINE__);
    press(WXK_DELETE);
    if (now()!="walk_1:1 walk_1:1 Body.png:1 walk_2:2" || !picked({2}) || !undo() || !undo() || !undo()) return failure(__LINE__);
    // Replacing keeps the hold.
    choose(keysOf({0,2}));
    answers.source=text(faceSheet);
    if (!run("Replace Artwork...") || now()!="smile:2 Body.png:1 smile:2" || !undo()) return failure(__LINE__);
    // Copies go behind the selection, also in another clip.
    if (!selectAll() || !picked({0,1,2})) return failure(__LINE__);
    transfer(false);
    choose(keysOf({0}));
    transfer(true);
    if (now()!="walk_1:2 walk_1:2 Body.png:1 walk_2:2 Body.png:1 walk_2:2" || !picked({1,2,3}) || !undo()) return failure(__LINE__);
    choose({"/clips/idle"});
    transfer(true);
    if (clip_!="idle" || now()!="smile:1 walk_1:2 Body.png:1 walk_2:2" || !undo()) return failure(__LINE__);
    // Dropping an image on a block inserts it there.
    choose({"/clips/drawn"});
    if (!drop("Art/Face.png",lane_->ClientToScreen(lane_->centre(0)-wxPoint(4,0)),owner_.revision()) ||
        now()!="Face.png:1 walk_1:2 Body.png:1 walk_2:2" || !picked({0}) || !undo()) return failure(__LINE__);
    answers.source="";
    answers.rows={0};
    if (!drop(faceSheet,canvas_->ClientToScreen(wxPoint(20,20)),owner_.revision()) || answers.source!=text(faceSheet) ||
        now()!="walk_1:2 Body.png:1 walk_2:2 smile:1" || !undo()) return failure(__LINE__);

    // The rectangle and pivot of an image of its own.
    choose(keysOf({0}));
    editImage(true);
    if (edited() || editButton_->IsEnabled()) return failure(__LINE__); // A sprite belongs to its spritesheet.
    choose(keysOf({1}));
    if (!edited() || handles().size()!=8) return failure(__LINE__);
    auto point=[&](Vec2 at) {
        const auto pixel=camera_.view().apply(at);
        const auto size=canvas_->GetClientSize();
        return wxPoint(int(std::lround(pixel.x*float(size.x)/camera_.extent.x)),int(std::lround(pixel.y*float(size.y)/camera_.extent.y)));
    };
    auto pull=[&](Vec2 from,Vec2 to) {
        wxMouseEvent a(wxEVT_LEFT_DOWN),b(wxEVT_MOTION);
        a.SetLeftDown(true);
        a.SetPosition(point(from));
        b.SetPosition(point(to));
        down(a);
        motion(b);
        up();
    };
    pull({0,8},{4,8});
    auto source=[&] { return clip()->exposures[1].source.value_or(RectI{}); };
    if (source()!=RectI{4,0,28,16} || clip()->exposures[1].pivot!=Vec2{16,16}) return failure(__LINE__);
    pull({10,8},{2,8}); // Inside it moves, up to the edge of the image.
    if (source()!=RectI{0,0,28,16}) return failure(__LINE__);
    pull({16,16},{20,18});
    if (clip()->exposures[1].pivot!=Vec2{20,18} || !run("Pivot Centre") || clip()->exposures[1].pivot!=Vec2{14,8}) return failure(__LINE__);
    // An edit keeps the view.
    fit_=false;
    camera_.zoom=7;
    const auto zoom=camera_.zoom;
    press(WXK_RIGHT,true);
    if (fit_ || camera_.zoom!=zoom) return failure(__LINE__);
    wxKeyEvent arrow(wxEVT_KEY_DOWN); // On the strip the arrows select.
    arrow.m_keyCode=WXK_LEFT;
    arrow.SetEventObject(lane_);
    key(arrow);
    if (!picked({0}) || clip()->exposures[1].pivot!=Vec2{24,8}) return failure(__LINE__);
    choose(keysOf({1}));
    if (clip()->exposures[1].pivot!=Vec2{24,8} || !run("Use Whole Image") || clip()->exposures[1].source) return failure(__LINE__);
    editImage(false);
    for (int i=0;i<200 && doc_->text!=original;++i) if (!undo()) return failure(__LINE__);
    return doc_->text==original || failure(__LINE__);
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
        // Exposures have no rows. Their properties belong to the selection in the view.
        {
            const auto text=page->doc->text;
            auto pick=[&](const std::string& key) { return panel->navigateGeometry(key) && panel->primary()==key && panel->nodeKey()=="/clips/walk"; };
            if (!pick("/clips/walk/frames/0") || !set("hold",wxVariant("4")) || read(file)["clips"]["walk"]["frames"][0]["hold"]!=4 ||
                fields_->GetPropertyByName("px") || panel->primary()!="/clips/walk/frames/0" || !session_->undo()) return fail(__LINE__);
            refresh();
            if (page->doc->text!=text || panel->primary()!="/clips/walk/frames/0") return fail(__LINE__);
            // Edit Sprite opens the spritesheet and changes nothing.
            const auto commands=panel->commands();
            const auto edit=std::ranges::find(commands,wxString("Edit Sprite"),&Command::label);
            if (edit==commands.end() || !edit->enabled) return fail(__LINE__);
            edit->run();
            if (active()->doc->path!=bodySheet || !active()->designing() || active()->visual->primary()!="/grids/0/names/0" ||
                active()->doc->modified()) return fail(__LINE__);
            page=show(file);
            refresh();
        }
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

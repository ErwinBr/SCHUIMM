// The native smoke test of the sprite animation editor (DevKit --test-animation).
#include "AnimationPanel.h"
#include "AnimationDialogs.h"
#include "ResourceDesk.h"
#include "SmokeTools.h"
#include <wx/choice.h>
#include <wx/combobox.h>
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
    wxString source, hold, suggested;
    std::size_t listed=0;
    bool usable=true; // Whether the dialog could be confirmed.
    Answers() { Register(); }
    ~Answers() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        ++seen;
        title=dialog->GetTitle();
        if (auto* box=dynamic_cast<wxMessageDialog*>(dialog)) message=box->GetMessage();
        if (auto* entry=dynamic_cast<wxTextEntryDialog*>(dialog)) { entry->SetValue(name); return answer==wxID_YES ? int(wxID_OK) : answer; }
        if (title=="New Clip") {
            std::vector<wxTextCtrl*> fields;
            for (auto* child : dialog->GetChildren()) if (auto* field=dynamic_cast<wxTextCtrl*>(child)) fields.push_back(field);
            if (!name.empty()) fields.at(0)->SetValue(name);
            if (!fps.empty()) fields.at(1)->SetValue(fps);
            usable=dialog->FindWindow(wxID_OK)->IsEnabled();
            return usable ? answer : wxID_CANCEL;
        }
        if (title=="Add Event" || title=="Rename Event") {
            for (auto* child : dialog->GetChildren()) {
                if (auto* field=dynamic_cast<wxComboBox*>(child)) { suggested=field->GetValue(); field->SetValue(name); }
                else if (auto* number=dynamic_cast<wxTextCtrl*>(child); number && !fps.empty()) number->SetValue(fps);
            }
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
            auto* list=dynamic_cast<wxVListBox*>(wxWindow::FindWindowByName("Artwork list",dialog));
            auto* held=dynamic_cast<wxTextCtrl*>(wxWindow::FindWindowByName("Hold",dialog));
            usable=from && list && held;
            if (!usable) return wxID_CANCEL;
            if (!source.empty() && from->SetStringSelection(source)) send(from,wxEVT_CHOICE);
            source=from->GetStringSelection();
            listed=list->GetItemCount();
            for (int i : rows) if (list->HasMultipleSelection()) list->Select(std::size_t(i)); else list->SetSelection(i);
            send(list,wxEVT_LISTBOX);
            if (!hold.empty()) held->SetValue(hold);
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

// The ruler, playhead and scale, on the clip of smokeExposures: holds of 2, 1 and 2.
bool AnimationPanel::smokeTimeline()
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Timeline interaction failed at line %d, frame %llu, left %g, %g pixels\n",at,
                     static_cast<unsigned long long>(frame()),lane_->scale().left,lane_->scale().pixels);
        return false;
    };
    auto mouse=[&](wxEventType type,int x,int y) {
        wxMouseEvent e(type);
        e.SetPosition({x,y});
        e.SetEventObject(lane_);
        lane_->GetEventHandler()->ProcessEvent(e);
    };
    auto press=[&](wxEventType type,int x) { mouse(type,x,lane_->ruler().height/2); };
    auto at=[&](double frame) { return int(std::lround(lane_->scale().x(frame))); };
    auto click=[&](const char* name) {
        auto* button=timelineBar_->control(name);
        if (!button || !button->IsEnabled()) return false;
        wxCommandEvent event(wxEVT_BUTTON,button->GetId());
        event.SetEventObject(button);
        button->GetEventHandler()->ProcessEvent(event);
        return true;
    };
    auto type=[&](int code) {
        wxKeyEvent e(wxEVT_KEY_DOWN);
        e.m_keyCode=code;
        key(e);
    };
    if (!clip() || clip()->length!=5) return failure(__LINE__);
    const auto text=doc_->text;
    // Moving the playhead changes neither the selection nor the document.
    choose(keysOf({0}));
    for (const auto& [name,to] : {std::pair{"First Frame",0},std::pair{"Next Frame",1},std::pair{"Next Exposure",2},std::pair{"Next Exposure",3},
                                     std::pair{"Next Exposure",3},std::pair{"Last Frame",4},std::pair{"Next Frame",4},std::pair{"Previous Exposure",3},
                                     std::pair{"Previous Exposure",2},std::pair{"Previous Frame",1},std::pair{"Previous Exposure",0},std::pair{"Previous Exposure",0}})
        if (!click(name) || frame()!=std::uint64_t(to) || chosen()!=Indices{0}) return failure(__LINE__);
    for (const auto& [code,to] : {std::pair<int,int>{'.',1},std::pair<int,int>{WXK_DOWN,2},std::pair<int,int>{',',1},std::pair<int,int>{WXK_UP,0}}) {
        type(code);
        if (frame()!=std::uint64_t(to)) return failure(__LINE__);
    }
    press(wxEVT_LEFT_DOWN,at(1.5));
    if (!lane_->dragging() || frame()!=1) return failure(__LINE__);
    press(wxEVT_MOTION,at(2.5));
    if (frame()!=2 || shown()->index!=1) return failure(__LINE__);
    press(wxEVT_MOTION,at(5)+500);
    refresh(); // A redraw during the drag does not end it.
    if (frame()!=4 || !lane_->dragging()) return failure(__LINE__);
    press(wxEVT_LEFT_UP,at(0)-500);
    if (frame()!=0 || lane_->dragging() || chosen()!=Indices{0} || doc_->text!=text) return failure(__LINE__);
    // Scrubbing leaves the view of a single image, which shows only the selection.
    choose(keysOf({1}));
    editImage(true);
    if (!edited() || frame()!=2) return failure(__LINE__);
    click("Last Frame");
    if (edited() || frame()!=4) return failure(__LINE__);
    // Zoom keeps the frame under the mouse. A short clip always starts at the left.
    const double usual=lane_->scale().pixels;
    click("Zoom Timeline In");
    if (lane_->scale().pixels<=usual) return failure(__LINE__);
    click("Fit Timeline");
    if (lane_->scale().left!=0 || lane_->scale().x(5)>lane_->lane().width+1) return failure(__LINE__);

    // The longest clip that the runtime accepts.
    constexpr auto longest=int(animation::maxClipLength);
    setHold({1},longest-4);
    if (clip()->length!=animation::maxClipLength) return failure(__LINE__);
    click("Fit Timeline");
    const double width=lane_->lane().width;
    if (std::abs(lane_->scale().x(double(longest))-width)>1) return failure(__LINE__);
    click("Last Frame");
    for (int i=0;i<90;++i) lane_->zoom(1.25);
    if (frame()!=animation::maxClipLength-1 || lane_->scale().visible(width)>100 || at(double(frame()))<0 || at(double(frame()))>width) return failure(__LINE__);
    click("Previous Exposure"); // Starts of the last and the second exposure.
    if (frame()!=animation::maxClipLength-2) return failure(__LINE__);
    click("Previous Exposure");
    if (frame()!=2 || at(2)<0 || at(3)>width+1) return failure(__LINE__);
    // Held at the edge, a drag on the ruler goes on.
    press(wxEVT_LEFT_DOWN,int(width)-2);
    const auto before=frame();
    const double left=lane_->scale().left;
    for (int i=0;i<200;++i) lane_->scrollOn();
    if (lane_->scale().left<=left || frame()<=before) return failure(__LINE__);
    lane_->cancel();
    lane_->Refresh();
    lane_->Update(); // Paints the long block and its ruler.
    if (!owner_.undo()) return failure(__LINE__);
    sync(false);
    if (clip()->length!=5 || frame()>4 || doc_->text!=text) return failure(__LINE__);
    // A page is filled before it has its real width. The scale chosen then follows the width, a zoomed one does not.
    const auto size=lane_->GetSize();
    lane_->SetSize(lane_->FromDIP(30),size.y);
    lane_->restart();
    refresh();
    if (lane_->scale().pixels>=usual) return failure(__LINE__);
    lane_->SetSize(size);
    if (lane_->scale().pixels!=usual) return failure(__LINE__);
    lane_->zoom(1.25);
    const double zoomed=lane_->scale().pixels;
    lane_->SetSize(size.x-lane_->FromDIP(10),size.y);
    lane_->SetSize(size);
    if (lane_->scale().pixels!=zoomed) return failure(__LINE__);
    lane_->restart();
    refresh();
    return (lane_->scale().pixels==usual || failure(__LINE__)) && smokePlayback();
}

// The same clip at 13 FPS, which repeats. Time is given, so the result does not depend on the machine.
bool AnimationPanel::smokePlayback()
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Playback failed at line %d, frame %llu, %zu onion skins\n",at,static_cast<unsigned long long>(frame()),skins_);
        return false;
    };
    auto click=[&](const char* name) {
        auto* control=timelineBar_->control(name);
        if (!control || !control->IsEnabled()) return false;
        auto* check=dynamic_cast<wxToggleButton*>(control);
        if (check) check->SetValue(!check->GetValue());
        wxCommandEvent event(check ? wxEVT_TOGGLEBUTTON : wxEVT_BUTTON,control->GetId());
        event.SetEventObject(control);
        control->GetEventHandler()->ProcessEvent(event);
        return true;
    };
    auto type=[&](int code) {
        wxKeyEvent e(wxEVT_KEY_DOWN);
        e.m_keyCode=code;
        key(e);
    };
    auto frames=[&](double count) { advance(count/ *clip()->fps); };
    const auto text=doc_->text;
    choose(keysOf({0}));
    if (!clip()->fps || !clip()->loop || !click("Stop") || frame()!=0 || clock_.IsRunning()) return failure(__LINE__);
    // A step is limited to a quarter of a second, 3.25 frames here.
    if (!click("Play") || !timelineBar_->control("Pause") || !clock_.IsRunning()) return failure(__LINE__);
    frames(1.5);
    if (frame()!=1) return failure(__LINE__);
    frames(1);
    if (frame()!=2 || chosen()!=Indices{0} || shown()->index!=1) return failure(__LINE__);
    // Edits and selections leave the playback alone.
    setHold({2},3);
    choose(keysOf({0}));
    if (!playback_.playing() || frame()!=2 || clip()->length!=6) return failure(__LINE__);
    if (!owner_.undo()) return failure(__LINE__);
    sync(false);
    if (!playback_.playing() || frame()!=2 || doc_->text!=text) return failure(__LINE__);
    type(WXK_SPACE);
    if (playback_.playing() || clock_.IsRunning() || !timelineBar_->control("Play")) return failure(__LINE__);
    frames(2);
    if (frame()!=2) return failure(__LINE__);
    // The fraction of a frame is kept.
    type(WXK_SPACE);
    frames(.6);
    if (frame()!=3) return failure(__LINE__);
    // Moving the playhead pauses.
    type(',');
    if (playback_.playing() || clock_.IsRunning() || frame()!=2) return failure(__LINE__);
    // Frames 2 and 3 only, again and again, and then once.
    type('[');
    type('.');
    type(']');
    if (playback_.range()!=visual::PreviewPlayback::Range{2,4} || !status_->GetLabel().Contains("frames 2 to 3")) return failure(__LINE__);
    if (playback_.loop()!=*clip()->loop) return failure(__LINE__);
    if (!playback_.loop()) click("Repeat Preview");
    click("Restart");
    for (int to : {3,2,3,2}) { frames(1.0001); if (frame()!=std::uint64_t(to)) return failure(__LINE__); }
    click("Repeat Preview");
    frames(3);
    if (playback_.playing() || clock_.IsRunning() || frame()!=3) return failure(__LINE__);
    timelineBar_->chooseSpeed(animation::playbackSpeedOne/2);
    if (!status_->GetLabel().Contains("at 0.5x")) return failure(__LINE__);
    click("Play"); // From the start again.
    frames(1.9);
    if (frame()!=2 || !playback_.playing()) return failure(__LINE__);
    frames(.2);
    if (frame()!=3) return failure(__LINE__);
    lane_->Refresh();
    lane_->Update(); // Paints the range.
    timelineBar_->chooseSpeed(animation::playbackSpeedOne);
    click("Preview Whole Clip");
    if (playback_.limited() || doc_->text!=text) return failure(__LINE__);
    // Hidden, nothing plays.
    click("Restart");
    suspend();
    if (playback_.playing() || clock_.IsRunning()) return failure(__LINE__);
    resume();

    // Onion skins are exposures, and only while the preview stands still.
    const auto before=camera_.center;
    onion_={true,2,2,.5f};
    playback_.seek(2);
    refresh();
    for (const auto& [playing,count] : {std::pair{false,2u},std::pair{true,0u}}) {
        if (playing) click("Play");
        // Artwork arrives in the background.
        for (int i=0;i<200 && (i<2 || skins_!=count);++i) {
            canvas_->Refresh(false);
            canvas_->Update();
            verifyCanvasFrame(*canvas_);
            wxMilliSleep(5);
        }
        if (skins_!=count) return failure(__LINE__);
    }
    pause();
    onion_={};
    playback_.reset(timing());
    refresh();
    return ((camera_.center==before && doc_->text==text) || failure(__LINE__)) && smokeEvents();
}

// The event strip, on the same clip. Every step is undone at the end.
bool AnimationPanel::smokeEvents()
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Events failed at line %d, frame %llu, %s, %s\n%s\n",at,static_cast<unsigned long long>(frame()),
                     utf8(status_->GetLabel()).c_str(),primary().c_str(),doc_->text.c_str());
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
    auto now=[&] {
        std::string out;
        for (const auto& e : playedEvents(*clip())) out+=(out.empty() ? "" : " ")+e.name+"@"+std::to_string(e.frame);
        return out;
    };
    auto picked=[&](Indices wanted) { return marked()==wanted && chosen().empty(); };
    auto at=[&](double frame) { return wxPoint(int(std::lround(lane_->scale().x(frame))),lane_->events().y+lane_->events().height/2); };
    auto mouse=[&](wxEventType type,wxPoint point,bool shift=false,bool command=false) {
        wxMouseEvent e(type);
        e.SetPosition(point);
        e.SetShiftDown(shift);
        e.SetControlDown(command);
        e.SetEventObject(lane_);
        lane_->GetEventHandler()->ProcessEvent(e);
    };
    auto click=[&](double frame,bool shift=false,bool command=false) {
        mouse(wxEVT_LEFT_DOWN,at(frame),shift,command);
        mouse(wxEVT_LEFT_UP,at(frame),shift,command);
    };
    auto drag=[&](double from,double to) {
        mouse(wxEVT_LEFT_DOWN,at(from));
        mouse(wxEVT_MOTION,at(to));
        mouse(wxEVT_LEFT_UP,at(to));
    };
    auto press=[&](int code,bool shift=false,bool alt=false,bool command=false) {
        wxKeyEvent e(wxEVT_KEY_DOWN);
        e.m_keyCode=code;
        e.SetShiftDown(shift);
        e.SetAltDown(alt);
        e.SetControlDown(command);
        key(e);
    };
    Answers answers;
    const auto text=doc_->text;
    const bool looped=*clip()->loop;
    if (!clip()->events.empty() || clip()->length!=5 || !looped) return failure(__LINE__);
    // At the playhead with the button, and where the designer double-clicks. Names are suggested.
    seek(0);
    answers.name="two words";
    if (!run("Add Event...") || answers.usable || doc_->text!=text) return failure(__LINE__);
    answers.name="step";
    if (!run("Add Event...") || now()!="step@0" || !picked({0})) return failure(__LINE__);
    answers.fps="5"; // The end of a loop.
    if (!run("Add Event...") || answers.usable) return failure(__LINE__);
    answers.fps="";
    answers.name="dust";
    mouse(wxEVT_LEFT_DCLICK,at(2.5));
    if (answers.suggested!="step" || now()!="step@0 dust@2" || !picked({1}) || frame()!=2) return failure(__LINE__);
    // Clicks select one, more and all. The playhead comes along and no event is reported.
    click(0);
    if (!picked({0}) || frame()!=0 || primary()!=clipKey(clip_)+"/events/0") return failure(__LINE__);
    click(2,false,true);
    if (!picked({0,1})) return failure(__LINE__);
    click(3.5);
    if (!marked().empty() || primary()!=clipKey(clip_) || frame()!=3) return failure(__LINE__);
    // A drag is one change, within the clip. Escape leaves everything as it was.
    const auto before=doc_->text;
    mouse(wxEVT_LEFT_DOWN,at(2));
    mouse(wxEVT_MOTION,at(4));
    if (!lane_->dragging() || !status_->GetLabel().Contains("Frame 4")) return failure(__LINE__);
    cancel();
    mouse(wxEVT_LEFT_UP,at(4));
    if (lane_->dragging() || doc_->text!=before) return failure(__LINE__);
    drag(2,0);
    if (now()!="step@0 dust@0" || !picked({1})) return failure(__LINE__);
    // Events on one frame: clicking again goes to the next one, and their order can change.
    click(0);
    if (!picked({0})) return failure(__LINE__);
    click(0);
    if (!picked({1}) || run("Happens Later") || !run("Happens Earlier") || now()!="dust@0 step@0" || !picked({0})) return failure(__LINE__);
    if (!undo() || !undo() || now()!="step@0 dust@2") return failure(__LINE__);
    drag(2,9);
    if (now()!="step@0 dust@4" || !undo()) return failure(__LINE__);
    // The keyboard: along the events, a frame aside, a copy at the playhead, and away.
    click(0);
    press(WXK_RIGHT);
    if (!picked({1}) || frame()!=2) return failure(__LINE__);
    press(WXK_RIGHT,false,true);
    if (now()!="step@0 dust@3" || frame()!=3) return failure(__LINE__);
    seek(4);
    press('D',false,false,true);
    if (now()!="step@0 dust@3 dust@4" || !picked({2})) return failure(__LINE__);
    answers.name="land";
    press(WXK_F2);
    if (now()!="step@0 dust@3 land@4" || answers.suggested!="dust") return failure(__LINE__);
    press(WXK_HOME,true);
    if (!picked({0,1,2})) return failure(__LINE__);
    // The preview reports events, in their order, and the repeat starts again. Time is given.
    playback_.seek(0);
    choose({clipKey(clip_)});
    playback_.play();
    playbackChanged();
    const double rate=*clip()->fps;
    advance(1/rate);
    if (!status_->GetLabel().StartsWith("Passed step at 0")) return failure(__LINE__);
    advance(3.1/rate);
    advance(1/rate);
    if (!status_->GetLabel().StartsWith("Passed dust at 3, land at 4, step at 0") || playback_.passed().size()!=4) return failure(__LINE__);
    lane_->Refresh();
    lane_->Update(); // Paints passed events.
    seek(3);
    if (!playback_.passed().empty() || status_->GetLabel().Contains("Passed")) return failure(__LINE__);
    // Events stay on their frames, or follow. Lost ones need an answer.
    const auto three=doc_->text;
    setHold({0},3);
    if (now()!="step@0 dust@3 land@4" || !undo()) return failure(__LINE__);
    follow_=true;
    refresh();
    setHold({0},3);
    if (now()!="step@0 dust@4 land@5" || !status_->GetLabel().Contains("Events follow") || !undo() || doc_->text!=three) return failure(__LINE__);
    follow_=false;
    for (const auto& [answer,result] : {std::pair{int(wxID_CANCEL),"step@0 dust@3 land@4"},std::pair{int(wxID_YES),"step@0 dust@2 land@2"},std::pair{int(wxID_NO),"step@0"}}) {
        answers.answer=answer;
        choose(keysOf({2}));
        removeExposures();
        if (answers.title!="Events" || !answers.message.Contains("land at frame 4 would move to frame 2") || now()!=result) return failure(__LINE__);
        if (answer!=wxID_CANCEL && !undo()) return failure(__LINE__);
        if (doc_->text!=three) return failure(__LINE__);
    }
    // The drawing behind a removed one takes its place, with the same frame numbers.
    follow_=true;
    answers.answer=wxID_CANCEL;
    choose(keysOf({0}));
    removeExposures();
    if (!answers.message.Contains("step at frame 0 would stay there, on another drawing") || !answers.message.Contains("delete it,") || doc_->text!=three) return failure(__LINE__);
    follow_=false;
    // The end of a clip that plays once, and back to a loop.
    answers.answer=wxID_OK;
    apply([&](AnimationEdit& edit) { return edit.setLoop(clip_,false); },Keys{clipKey(clip_)});
    drag(4,9);
    if (now()!="step@0 dust@3 land@5" || frame()!=4) return failure(__LINE__);
    lane_->Refresh();
    lane_->Update();
    apply([&](AnimationEdit& edit) { return edit.setLoop(clip_,true); });
    if (answers.title!="Events" || now()!="step@0 dust@3 land@4") return failure(__LINE__);
    press(WXK_END);
    press(WXK_DELETE);
    if (now()!="step@0 dust@3" || primary()!=clipKey(clip_)) return failure(__LINE__);
    for (int i=0;i<40 && doc_->text!=text;++i) if (!undo()) return failure(__LINE__);
    choose(keysOf({0}));
    playback_.reset(timing());
    refresh();
    return doc_->text==text || failure(__LINE__);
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
    if (!picked({0}) || frame()!=1) return failure(__LINE__);
    click(2,true);
    if (!picked({0,1,2})) return failure(__LINE__);
    click(1,false,true);
    if (!picked({0,2})) return failure(__LINE__);
    click(2);
    if (!picked({2}) || frame()!=4) return failure(__LINE__);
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
    playback_.seek(0);
    if (run("Split at Playhead")) return failure(__LINE__);
    click(0);
    if (!run("Split at Playhead") || now()!="walk_1:1 walk_1:1 Body.png:1 walk_2:2" || !picked({0,1})) return failure(__LINE__);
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

    // A change from elsewhere during a drag ends the drag. Letting go then edits nothing.
    for (bool locked : {false,true}) {
        choose(keysOf({0}));
        const auto kept=doc_->text;
        lane(wxEVT_LEFT_DOWN,lane_->centre(2));
        lane(wxEVT_MOTION,lane_->centre(0)-wxPoint(4,0));
        if (!lane_->dragging()) return failure(__LINE__);
        if (!locked && !owner_.edit(doc_->path,kept+"\n")) return failure(__LINE__);
        sync(locked); // A build locks every document.
        if (lane_->dragging()) return failure(__LINE__);
        lane(wxEVT_MOTION,lane_->centre(0)-wxPoint(4,0));
        lane(wxEVT_LEFT_UP,lane_->centre(0)-wxPoint(4,0));
        if (doc_->text!=(locked ? kept : kept+"\n")) return failure(__LINE__);
        if (!locked) { if (!undo()) return failure(__LINE__); continue; }
        // Nothing edits a locked document: no drag, key, drop or command.
        click(0);
        drag(lane_->edge(0),lane_->edge(0)+wxPoint(3*step,0));
        press(WXK_DELETE);
        press(WXK_RIGHT,false,true);
        transfer(true);
        drop("Art/Face.png",lane_->ClientToScreen(lane_->centre(0)),owner_.revision());
        for (const char* title : {"Add Artwork...","Replace Artwork...","Duplicate","Remove","Add Event..."}) if (run(title)) return failure(__LINE__);
        if (doc_->text!=kept) return failure(__LINE__);
        sync(false);
    }

    if (!smokeTimeline()) return false;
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
            // Events as well, also one whose frame is wrong.
            if (!pick("/clips/walk/events/0") || !set("frame",wxVariant("1")) || read(file)["clips"]["walk"]["events"][0]["frame"]!=1 ||
                !set("event",wxVariant("land")) || read(file)["clips"]["walk"]["events"][0]["event"]!="land" || !session_->undo() || !session_->undo())
                return fail(__LINE__);
            refresh();
            if (page->doc->text!=text || panel->primary()!="/clips/walk/events/0") return fail(__LINE__);
            auto wrong=read(file);
            wrong["clips"]["walk"]["events"][0]["frame"]="two";
            if (!session_->edit(file,wrong.dump(2))) return fail(__LINE__);
            refresh();
            if (!pick("/clips/walk/events/0") || fields_->GetPropertyValueAsString("frame")!="two" || !fields_->GetPropertyByName("problem") ||
                !set("frame",wxVariant("2")) || read(file)["clips"]["walk"]["events"][0]["frame"]!=2 || !session_->undo() || !session_->undo()) return fail(__LINE__);
            refresh();
            if (page->doc->text!=text || !panel->navigateGeometry("/clips/walk/frames/0")) return fail(__LINE__);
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
            // With the room in conflict, it tells so at once instead of asking for a replacement.
            const auto room=session_->source(startRoom);
            const auto absolute=session_->absolute(startRoom);
            const auto disk=fs::readFile(absolute);
            const std::string other="{}";
            if (!disk || !fs::writeFileAtomically(absolute,std::as_bytes(std::span(other))) || !session_->refresh() ||
                !session_->documents().at(startRoom)->conflict) return fail(__LINE__);
            refresh();
            page=show(file);
            answers.answer=wxID_OK;
            if (!row("/clips/stride") || !page->visual->treeKey(WXK_DELETE,false) || answers.title!="Animation" ||
                !answers.message.Contains(startRoom) || page->doc->text!=text || session_->source(startRoom)!=room) return fail(__LINE__);
            if (!fs::writeFileAtomically(absolute,*disk) || !session_->refresh()) return fail(__LINE__);
            if (session_->documents().at(startRoom)->conflict && !session_->resolve(startRoom,true)) return fail(__LINE__);
            refresh();
            page=show(file);
            if (!row("/clips/stride") || !page->visual->treeKey(WXK_DELETE,false) || played()!="idle" || read(file)["clips"].contains("stride") || !session_->undo())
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
        {
            // The whole animation is renamed and deleted from Project Explorer. A name without an ending keeps the type.
            Answers answers;
            answers.answer=wxID_YES;
            answers.name="Renamed";
            select(file);
            const auto renamed=file.substr(0,file.rfind('/')+1)+"Renamed.anim.json";
            if (inFiles() || !fileKey(WXK_F2) || session_->index().contains(file) || !session_->index().contains(renamed) ||
                inFiles() || selection()!=renamed || session_->source(startRoom).find(renamed)==std::string::npos) return fail(__LINE__);
            if (!fileKey(WXK_DELETE) || session_->index().contains(renamed)) return fail(__LINE__);
            if (!session_->undo() || !session_->index().contains(renamed) || !session_->undo() || session_->source(file)!=saved) return fail(__LINE__);
            // On a clip these keys never reach the file.
            update();
            const Target clip{file,"/clips/"+roomSource(saved)["clips"].begin().key()};
            if (!project_.rows.contains(clip)) return fail(__LINE__);
            choose(project_,project_.rows.at(clip));
            if (selected_!=clip || fileKey(WXK_DELETE) || !session_->index().contains(file) || !closePages(true)) return fail(__LINE__);
        }
        ++stage;
    }
    for (const auto* name : {"Art/Body.png","Art/Face.png",bodySheet.c_str(),faceSheet.c_str(),file.c_str(),"Art"})
        if (auto removed=fs::remove(session_->absolute(name)); !removed) return fail(__LINE__);
    done=true;
    return true;
}
} // namespace kit

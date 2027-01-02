#include "Artwork.h"
#include "AnimationPanel.h"
#include "AnimationDialogs.h"
#include "ArtworkDialog.h"
#include "Fields.h"
#include "Properties.h"
#include "ReferenceDialogs.h"
#include <wx/choice.h>

namespace kit {
using animation::SpriteDefinition;
namespace {
constexpr float marginPixels = 24, handlePixels = 4, grabPixels = 7;
constexpr Vec2 bottomCentre{.5f,1};
std::string number(float value) { return utf8(wxString::Format("%g",double(value))); }
int nearest(float value) { return int(std::lround(std::clamp(value,-1e6f,1e6f))); }
std::string counted(std::size_t n, const char* one, const char* many) { return std::to_string(n)+" "+(n==1 ? one : many); }
wxString lengthOf(const ClipView& clip)
{
    return text(counted(clip.length,"timeline frame","timeline frames")+(clip.fps ? ", "+secondsText(clip.length,*clip.fps) : ""));
}
} // namespace

AnimationPanel::AnimationPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
                               std::function<void()> changed, std::function<void()> picked)
    : DesignView(parent), art_(std::make_shared<Artwork>()), owner_(owner), doc_(std::move(doc)),
      changed_(std::move(changed)), picked_(std::move(picked)), sheets_(std::make_shared<SheetStore>())
{
    SetSizer(new wxBoxSizer(wxVERTICAL));
    controls();
    status_=new wxStaticText(this,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);
    CanvasOptions options;
    options.mappingChanged=[this](const std::optional<CanvasMapping>& mapping) {
        cancel();
        if (!mapping) return;
        camera_.extent={float(mapping->target.width),float(mapping->target.height)};
        if (fit_) fitView();
    };
    options.releaseArtwork=[art=art_] { art->release(); };
    options.report=[this](bool ok, const std::string& message) {
        if (ok) return;
        *art_->stop=true;
        poll_.Stop();
        failed_=true;
        failure_=message;
        cancel();
        if (canvas_) { refresh(); changed_(); }
    };
    split_=new wxSplitterWindow(this,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxSP_LIVE_UPDATE | wxSP_3DSASH);
    canvas_=createCanvas(split_,[this](Renderer2D& r) { return draw(r); },options);
    canvas_->SetName("Animation canvas");
    auto* timeline=new wxPanel(split_);
    ExposureLane::Actions actions;
    ExposureLane::Edits edits;
    actions.seek=[this](std::uint64_t frame) { seek(frame); };
    edits.pick=[this](Indices exposures,std::uint64_t frame) {
        const auto* current=clip();
        if (!current) return;
        playback_.seek(frame);
        choose(exposures.empty() ? Keys{current->key} : keysOf(exposures));
    };
    edits.move=[this](const Indices& exposures,int to) {
        arrange([&](AnimationEdit& edit,const std::string& name) { return edit.move(name,exposures,to); });
    };
    edits.hold=[this](int exposure,int hold) { setHold({exposure},hold); };
    edits.menu=[this] {
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
        refresh();
    };
    edits.open=[this] {
        const auto* one=single();
        if (one && one->standalone()) editImage(true);
        else openSprite();
    };
    EventStrip::Edits events;
    events.pick=[this](Indices marks,std::uint64_t frame) {
        const auto* current=clip();
        if (!current) return;
        seek(frame);
        choose(marks.empty() ? Keys{current->key} : eventKeys(marks));
    };
    events.move=[this](const Indices& marks,std::int64_t by,std::uint64_t to) {
        // An event whose own frame cannot be used gets one this way.
        arrange([&](AnimationEdit& edit,const std::string& name) {
            return marks.size()==1 ? edit.setEventFrame(name,marks,to) : edit.moveEvents(name,marks,by);
        },true);
    };
    events.add=[this](std::uint64_t frame) { addEvent(frame); };
    events.open=[this] { renameEvents(); };
    actions.key=[this](wxKeyEvent& event) { key(event); };
    actions.say=[this](const wxString& message) { if (message.empty()) showStatus(); else status_->SetLabelText(message); };
    // The buttons come first in the keyboard order.
    timelineBar_=new TimelineBar(timeline,"Exposure",playback_,[this] { playbackChanged(); });
    lane_=new ExposureLane(timeline,owner_,std::move(actions),std::move(edits),std::move(events));
    timelineBar_->attach(*lane_);
    auto* rows=new wxBoxSizer(wxVERTICAL);
    rows->Add(timelineBar_,0,wxEXPAND);
    rows->Add(lane_,1,wxEXPAND);
    timeline->SetSizer(rows);
    // The preview takes the room when the window grows.
    const int height=rows->GetMinSize().y;
    split_->SetMinimumPaneSize(FromDIP(80));
    split_->Bind(wxEVT_SPLITTER_SASH_POS_CHANGING,[this,height](wxSplitterEvent& e) {
        // The timeline stays usable. Only the preview can become that small.
        const int most=split_->GetClientSize().y-split_->GetSashSize()-height;
        e.SetSashPosition(std::max(split_->GetMinimumPaneSize(),std::min(e.GetSashPosition(),most)));
    });
    split_->SetSashGravity(1);
    split_->SplitHorizontally(canvas_,timeline,-height-split_->GetSashSize());
    GetSizer()->Add(split_,1,wxEXPAND);
    GetSizer()->Add(status_,0,wxALL | wxEXPAND,FromDIP(gap));
    bindInput();
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
        if (suspended_) return;
        if (!canvas_->IsShownOnScreen()) { suspend(); return; }
        if (art_->ready()) canvas_->Refresh(false);
    },poll_.GetId());
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
        const auto now=std::chrono::steady_clock::now();
        const std::chrono::duration<double> passed=now-std::exchange(ticked_,now);
        if (suspended_ || !canvas_->IsShownOnScreen()) pause();
        else advance(passed.count());
    },clock_.GetId());
    Bind(wxEVT_SHOW,&AnimationPanel::onShow,this);
    sync(false);
}
AnimationPanel::~AnimationPanel()
{
    // As in VisualPanel: a hide message can arrive after the members are gone.
    Unbind(wxEVT_SHOW,&AnimationPanel::onShow,this);
    poll_.Stop();
    clock_.Stop();
    *art_->stop=true;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    delete canvas_;
}
void AnimationPanel::onShow(wxShowEvent& event)
{
    if (event.IsShown()) resume();
    else suspend();
    event.Skip();
}
void AnimationPanel::resume()
{
    suspended_=false;
    refresh();
}
void AnimationPanel::suspend()
{
    suspended_=true;
    cancel();
    pause();
    poll_.Stop();
    suspendCanvas(*canvas_);
}
void AnimationPanel::cancel()
{
    drag_=Drag::None;
    crop_.reset();
    pivot_.reset();
    if (lane_) lane_->cancel();
    if (canvas_ && canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (canvas_) canvas_->Refresh(false);
}

void AnimationPanel::controls()
{
    bar_=new wxBoxSizer(wxHORIZONTAL);
    auto place=[this](wxSizer* row,wxWindow* control) {
        row->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2));
    };
    auto button=[&](const char* title,const char* help,std::function<void()> action) {
        auto* b=compactButton(this,title,help);
        b->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&) { cancel(); action(); refresh(); });
        place(bar_,b);
        return b;
    };
    auto* reference=button("Fit","Fit every drawing of the clip",[this] { fit_=true; fitView(); });
    button("100%","One artwork pixel per rendering pixel",[this] { fit_=false; camera_.zoom=1; });
    for (auto factor : {.8f,1.25f})
        button(factor<1 ? "-" : "+",factor<1 ? "Zoom out" : "Zoom in",[this,factor] {
            fit_=false;
            camera_.magnify(factor,camera_.extent*.5f);
        });
    bar_->AddSpacer(FromDIP(gap));
    originButton_=textToggle(this,"Origin",*reference);
    originButton_->SetToolTip("Show the point on which every drawing places its pivot");
    originButton_->Bind(wxEVT_TOGGLEBUTTON,[this](wxCommandEvent&) { origin_=originButton_->GetValue(); refresh(); });
    place(bar_,originButton_);
    editButton_=textToggle(this,"Edit Image",*reference);
    editButton_->SetToolTip("Edit the rectangle and pivot of an exposure that shows a PNG image directly");
    editButton_->Bind(wxEVT_TOGGLEBUTTON,[this](wxCommandEvent&) { editImage(editButton_->GetValue()); });
    place(bar_,editButton_);
    onionButton_=textToggle(this,"Onion Skin",*reference);
    onionButton_->SetToolTip("Show the previous exposures in red and the next ones in blue, while the preview does not play");
    onionButton_->Bind(wxEVT_TOGGLEBUTTON,[this](wxCommandEvent&) { onion_.on=onionButton_->GetValue(); refresh(); });
    place(bar_,onionButton_);
    button("Onion Settings...","Choose how many exposures the onion skin shows, and how strongly",[this] { onionMenu(); });
    followButton_=textToggle(this,"Events Follow",*reference);
    followButton_->SetToolTip("When you insert, remove, move or hold exposures differently, move events along with the exposure that they are on");
    followButton_->Bind(wxEVT_TOGGLEBUTTON,[this](wxCommandEvent&) { follow_=followButton_->GetValue(); refresh(); });
    place(bar_,followButton_);
    moreView_=compactButton(this,"...","More view controls");
    moreView_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) {
        wxMenu popup;
        for (auto* item : bar_->GetChildren())
            if (item->IsWindow() && !item->IsShown()) overflowItem(popup,item->GetWindow());
        if (popup.GetMenuItemCount()) moreView_->PopupMenu(&popup);
    });
    place(bar_,moreView_);
    GetSizer()->Add(bar_,0,wxEXPAND);

    second_=new wxBoxSizer(wxHORIZONTAL);
    choice_=new wxChoice(this,wxID_ANY);
    choice_->SetName("Clip");
    choice_->SetToolTip("The clip shown below");
    choice_->SetMinSize(FromDIP(wxSize(130,-1)));
    choice_->Bind(wxEVT_CHOICE,[this](wxCommandEvent&) {
        const auto index=choice_->GetSelection();
        if (index>=0 && std::size_t(index)<view_.clips.size()) choose({view_.clips[std::size_t(index)].key});
    });
    place(second_,choice_);
    actions_=std::make_unique<ActionRow>(this,[this] { refresh(); });
    second_->Add(actions_->sizer(),1,wxEXPAND | wxBOTTOM,FromDIP(gap/2));
    GetSizer()->Add(second_,0,wxEXPAND);
    Bind(wxEVT_SIZE,[this](wxSizeEvent& event) { event.Skip(); layoutRows(); });
}
void AnimationPanel::onionMenu()
{
    wxMenu popup;
    auto choices=[&](const wxString& title,const std::vector<int>& values,int now,const wxString& unit,auto set) {
        auto* list=new wxMenu;
        for (int value : values) {
            auto* item=list->AppendRadioItem(wxID_ANY,wxString::Format("%d",value)+unit);
            item->Check(value==now);
            list->Bind(wxEVT_MENU,[this,set,value](wxCommandEvent&) { set(value); onion_.on=true; refresh(); },item->GetId());
        }
        popup.AppendSubMenu(list,title);
    };
    std::vector<int> counts;
    for (int i=0;i<=maxOnionSkins;++i) counts.push_back(i);
    choices("Previous Exposures",counts,onion_.before,"",[this](int n) { onion_.before=n; });
    choices("Next Exposures",counts,onion_.after,"",[this](int n) { onion_.after=n; });
    choices("Opacity",{10,20,30,40,50,60,70,80,90,100},int(std::lround(onion_.opacity*100)),"%",[this](int n) { onion_.opacity=float(n)/100; });
    PopupMenu(&popup);
}
void AnimationPanel::layoutRows()
{
    const int width=GetClientSize().x;
    if (!actions_ || width<=0) return;
    fitRow(*this,*bar_,*moreView_);
    actions_->fit(width-choice_->GetEffectiveMinSize().x-FromDIP(gap/2));
    second_->Layout();
}

// --- Selection ------------------------------------------------------------------------------
const AnimationAlias* AnimationPanel::alias(const std::string& key) const
{
    const auto it=std::ranges::find(view_.aliases,key,&AnimationAlias::key);
    return it==view_.aliases.end() ? nullptr : &*it;
}
std::string AnimationPanel::nodeKey() const
{
    // Frames and events have no explorer rows of their own.
    const auto key=primary();
    const auto* owner=view_.owner(key);
    return owner ? owner->key : key;
}
void AnimationPanel::follow()
{
    const auto before=clip_;
    if (const auto* owner=view_.owner(primary())) clip_=owner->name;
    else if (!view_.clip(clip_)) clip_=view_.clips.empty() ? "" : view_.clips.front().name;
    if (clip_!=before) {
        playback_.reset(timing());
        clock_.Stop();
        if (lane_) lane_->restart();
    } else playback_.update(timing()); // An edit during playback shows at once.
    if (!playback_.playing()) clock_.Stop();
    // An edit keeps the view. Another clip or image gets a new one.
    if (const auto image=edited() ? edited()->image : std::string{}; clip_!=before || image!=framed_) {
        framed_=image;
        fit_=true;
        fitView();
    }
    if (lane_) showLane();
}
// A new selection is shown. After that the playhead moves freely. It is never taken from playback,
// so that exposures can be changed while the clip plays.
void AnimationPanel::showSelection()
{
    follow();
    const auto* current=clip();
    if (const auto events=marked(); !events.empty() && current->length) {
        const auto at=[&](int i) { return std::min<std::uint64_t>(current->events[std::size_t(i)].frame.value_or(current->length),current->length-1); };
        if (!playback_.playing() && std::ranges::none_of(events,[&](int i) { return at(i)==frame(); })) playback_.seek(at(*events.begin()));
        if (lane_) showLane();
        return;
    }
    const auto wanted=chosen();
    if (wanted.empty()) return;
    if (!playback_.playing() && !wanted.contains(current->at(frame())->index)) playback_.seek(current->exposures[std::size_t(*wanted.begin())].start);
    if (lane_) { showLane(); lane_->revealExposures(wanted); }
}
void AnimationPanel::seek(std::uint64_t to)
{
    pause();
    playback_.seek(to);
    if (edited()) { editing_=false; follow(); } // That view shows one exposure, the playhead any.
    refresh();
}
PreviewPlayback::Timing AnimationPanel::timing() const
{
    const auto* current=clip();
    return current ? PreviewPlayback::Timing{current->length,current->fps.value_or(0),current->loop.value_or(false),playedEvents(*current)} : PreviewPlayback::Timing{};
}
void AnimationPanel::playbackChanged()
{
    if (!playback_.playing()) clock_.Stop();
    else {
        if (edited()) { editing_=false; follow(); } // As in seek().
        if (!clock_.IsRunning()) {
            ticked_=std::chrono::steady_clock::now();
            clock_.Start(15);
        }
    }
    refresh();
}
void AnimationPanel::pause()
{
    playback_.pause();
    clock_.Stop();
}
void AnimationPanel::advance(double seconds)
{
    const auto before=frame();
    // The game limits one step in the same way, for example after a dialog.
    const auto passed=playback_.advance(animation::animationFlicks(std::min(seconds,.25)));
    if (!playback_.playing()) { pause(); refresh(); return; }
    if (frame()!=before) { showLane(); canvas_->Refresh(false); }
    else flash();
    if (passed.visited) showStatus();
}
Indices AnimationPanel::chosen() const
{
    Indices out;
    for (const auto& key : selected_) if (const auto* exposure=view_.exposure(key)) out.insert(exposure->index);
    return out;
}
Keys AnimationPanel::keysOf(const Indices& exposures) const
{
    Keys out;
    for (int i : exposures) out.insert(clipKey(clip_)+"/frames/"+std::to_string(i));
    return out;
}
Indices AnimationPanel::marked() const
{
    Indices out;
    for (const auto& key : selected_) if (const auto* event=view_.event(key)) out.insert(event->index);
    return out;
}
Keys AnimationPanel::eventKeys(const Indices& events) const
{
    Keys out;
    for (int i : events) out.insert(clipKey(clip_)+"/events/"+std::to_string(i));
    return out;
}
const Exposure* AnimationPanel::single() const { return selected_.size()==1 ? view_.exposure(primary()) : nullptr; }
const Exposure* AnimationPanel::edited() const
{
    const auto* one=editing_ ? single() : nullptr;
    return one && one->standalone() && !imageSize(one->image).isEmpty() ? one : nullptr;
}
Extent2D AnimationPanel::imageSize(const std::string& image) const
{
    const auto it=owner_.index().find(image);
    return it==owner_.index().end() || it->second.kind!=Kind::Image ? Extent2D{} : it->second.dimensions;
}
RectI AnimationPanel::crop(const Exposure& exposure) const
{
    const auto size=imageSize(exposure.image);
    return crop_ ? *crop_ : exposure.source.value_or(RectI{0,0,size.width,size.height});
}
void AnimationPanel::showLane()
{
    const auto* current=clip();
    lane_->show(current,chosen(),frame(),canModifyEntries());
    lane_->showEvents(current ? &current->events : nullptr,marked(),current ? current->rules() : EventRules{},canModifyEntries());
    flash();
    lane_->mark(playback_.limited() ? std::optional(playback_.range()) : std::nullopt);
    timelineBar_->show();
}
// Long enough to see, also when the preview has just ended on an event.
void AnimationPanel::flash()
{
    std::vector<animation::ClipEvent> recent;
    for (const auto& passed : playback_.passed()) if (passed.ago<animation::flicksPerSecond/4) recent.push_back(passed.event);
    lane_->flash(std::move(recent));
}
void AnimationPanel::select(const std::string& key, bool)
{
    cancel();
    selected_=known(key) ? Keys{key} : Keys{};
    showSelection();
    refresh();
}
void AnimationPanel::choose(Keys keys)
{
    selected_=std::move(keys);
    showSelection();
    refresh();
    picked_();
}
bool AnimationPanel::navigateGeometry(const std::string& pointer)
{
    std::string best;
    // Problems of an exposure lead to that exposure.
    if (const auto at=pointer.find("/frames/"); at!=pointer.npos)
        if (const auto* exposure=view_.exposure(pointer.substr(0,pointer.find('/',at+8)))) { choose({exposure->key}); return true; }
    if (const auto at=pointer.find("/events/"); at!=pointer.npos)
        if (const auto* event=view_.event(pointer.substr(0,pointer.find('/',at+8)))) { choose({event->key}); return true; }
    for (const auto& row : tree_.rows)
        if ((pointer==row.key || pointer.starts_with(row.key+"/")) && row.key.size()>best.size()) best=row.key;
    if (best.empty()) return false;
    choose({best});
    return true;
}
// Names change under edits, undo and external changes. A selection follows its name, or the only
// entry that is new when its own is the only one that is gone.
Keys AnimationPanel::reconciled(const Animation& next) const
{
    // Old key -> new key, for what stayed and for a single rename. Keys contain the names.
    auto successors=[](const auto& before,const auto& after) {
        std::map<std::string,std::string,std::less<>> out;
        Keys fresh;
        for (const auto& e : after) fresh.insert(e.key);
        std::vector<std::string> gone;
        for (const auto& e : before) {
            if (fresh.erase(e.key)) out.emplace(e.key,e.key);
            else gone.push_back(e.key);
        }
        if (gone.size()==1 && fresh.size()==1) out.emplace(gone.front(),*fresh.begin());
        return out;
    };
    if (selected_.empty()) return {};
    const auto clips=successors(view_.clips,next.clips),aliases=successors(view_.aliases,next.aliases);
    auto follow=[](const auto& all,const std::string& key) {
        const auto it=all.find(key);
        return it==all.end() ? std::string{} : it->second;
    };
    Keys out;
    for (const auto& key : selected_) {
        if (key==animationAliases) { if (!next.aliases.empty()) out.insert(key); continue; }
        if (const auto* exposure=view_.exposure(key)) {
            // Exposures have no names. Their places only mean something while none came or went.
            const auto* old=view_.owner(key);
            const auto now=follow(clips,old->key);
            const auto* same=now.empty() ? nullptr : next.owner(now);
            if (!same) continue;
            if (same->exposures.size()==old->exposures.size()) out.insert(same->exposures[std::size_t(exposure->index)].key);
            else return {same->key};
            continue;
        }
        if (const auto* event=view_.event(key)) { // As exposures.
            const auto* old=view_.owner(key);
            const auto now=follow(clips,old->key);
            const auto* same=now.empty() ? nullptr : next.owner(now);
            if (!same) continue;
            if (same->events.size()!=old->events.size()) return {same->key};
            out.insert(same->events[std::size_t(event->index)].key);
            continue;
        }
        for (const auto& now : {follow(clips,key),follow(aliases,key)})
            if (!now.empty()) out.insert(now);
    }
    return out;
}
void AnimationPanel::sync(bool readOnly)
{
    readOnly_=readOnly || doc_->missing || doc_->conflict || !doc_->model.supported;
    const auto revision=sourceRevision(doc_->text);
    if (revision!=shown_ || readOnly_) cancel();
    if (revision!=shown_ || synced_!=owner_.revision()) {
        auto inputs=previewInputs(owner_,doc_->path);
        synced_=owner_.revision();
        if (revision!=shown_ || inputs!=inputs_) {
            inputs_=std::move(inputs);
            auto next=readAnimation(owner_,doc_->path,*sheets_);
            selected_=reconciled(next);
            // A clip that was renamed stays on the canvas, also while something else is selected.
            if (!next.clip(clip_) && next.clips.size()==view_.clips.size())
                for (const auto& entry : next.clips) if (!view_.clip(entry.name)) { clip_=entry.name; break; }
            lane_->show(nullptr,{},0,false); // It refers to the old clip.
            view_=std::move(next);
            tree_=animationTree(view_);
            shown_=revision;
            follow();
            if (fit_) fitView();
            ++generation_;
        }
    }
    refresh();
}

// --- View -----------------------------------------------------------------------------------
float AnimationPanel::dip(float value) const
{
    return value*static_cast<float>(canvas_->FromDIP(100))/100.f*static_cast<float>(canvas_->GetContentScaleFactor());
}
const Exposure* AnimationPanel::shown() const
{
    const auto* current=clip();
    return current ? current->at(frame()) : nullptr;
}
// Every drawing of the clip fits, so that the view does not move from one to the next.
void AnimationPanel::fitView()
{
    if (!canvas_ || camera_.extent==Vec2{}) return;
    Vec2 low{},high{};
    bool any=false;
    if (const auto* one=edited()) {
        // The pivot may lie outside the image.
        const auto size=imageSize(one->image);
        const auto r=crop(*one);
        const Vec2 at{float(r.x)+one->pivot.x,float(r.y)+one->pivot.y};
        low={std::min(0.f,at.x),std::min(0.f,at.y)};
        high={std::max(float(size.width),at.x),std::max(float(size.height),at.y)};
        any=true;
    } else if (const auto* current=clip()) for (const auto& exposure : current->exposures) if (const auto& drawing=exposure.drawing) {
        const Vec2 a{-drawing->pivot.x,-drawing->pivot.y};
        const Vec2 b=a+Vec2{float(drawing->source.width),float(drawing->source.height)};
        low={std::min(low.x,a.x),std::min(low.y,a.y)};
        high={std::max(high.x,b.x),std::max(high.y,b.y)};
        any=true;
    }
    if (!any) { low={-32,-32}; high={32,32}; }
    camera_.fit(high-low,dip(marginPixels));
    camera_.center=(low+high)*.5f;
}
Status AnimationPanel::draw(Renderer2D& r)
{
    r.clear(ink(Role::Canvas));
    if (suspended_ || !doc_->model.supported || shown_!=sourceRevision(doc_->text)) return {};
    const auto* exposure=shown();
    const auto* whole=edited();
    std::optional<SpriteDefinition> drawing;
    if (whole) {
        const auto size=imageSize(whole->image);
        if (auto asset=AssetPath::parse(whole->image)) drawing=SpriteDefinition{std::move(*asset),{0,0,size.width,size.height},{}};
    } else if (exposure) drawing=exposure->drawing;
    const auto* current=clip();
    const auto skins=current && !whole && !playback_.playing() ? onionSkins(*current,frame(),onion_) : std::vector<OnionSkin>{};
    // The artwork cache keeps its limits and revisions for a scene of images. What is on the canvas
    // comes first. The other images of the clip follow while they fit, so that playback finds them ready.
    Scene scene;
    Keys images;
    std::uint64_t room=Artwork::imageBudget;
    auto want=[&](const SpriteDefinition& art,bool always) {
        auto name=art.image.string();
        if (images.contains(name)) return true;
        const auto size=imageSize(name);
        const auto bytes=std::uint64_t(size.width)*std::uint64_t(size.height)*4;
        if (!always && (size.isEmpty() || bytes>room)) return false;
        room-=std::min(room,bytes);
        auto& element=scene.elements.emplace_back();
        element.pointer=element.artwork=name;
        images.insert(std::move(name));
        return true;
    };
    bool cut=false;
    if (drawing) want(*drawing,true);
    for (const auto& skin : skins)
        if (const auto& art=current->exposures[std::size_t(skin.exposure)].drawing; art && !want(*art,false)) cut=true;
    if (current && exposure && !whole) for (std::size_t i=1;i<current->exposures.size();++i)
        if (const auto& art=current->exposures[(std::size_t(exposure->index)+i)%current->exposures.size()].drawing) want(*art,false);
    bool changed=art_->reserve(scene,{},owner_.index());
    changed|=art_->prepare(r,owner_,{},drawing ? drawing->image.string() : std::string{});
    changed|=std::exchange(onionCut_,cut)!=cut;
    if (changed) CallAfter([this] { changed_(); showStatus(); });
    if (art_->job.valid()) { if (!poll_.IsRunning()) poll_.Start(30); }
    else poll_.Stop();

    checkerboard(r,{0,0,camera_.extent.x,camera_.extent.y},camera_.extent,dip(14));
    const auto camera=camera_.view();
    auto show=[&](const SpriteDefinition& art,Color tint) {
        const auto asset=art_->assets.find(art.image.string());
        if (asset==art_->assets.end() || !asset->second.texture) return false;
        const auto& area=art.source;
        Sprite image;
        image.texture=asset->second.texture.get();
        image.source=RectF{float(area.x),float(area.y),float(area.width),float(area.height)};
        image.destination={-art.pivot.x,-art.pivot.y,float(area.width),float(area.height)};
        image.transform=camera;
        image.tint=tint;
        r.drawSprite(image);
        return true;
    };
    skins_=0;
    for (const auto& skin : skins) if (const auto& art=current->exposures[std::size_t(skin.exposure)].drawing)
        skins_+=show(*art,skin.following ? Color{.45f,.7f,1,skin.opacity} : Color{1,.45f,.45f,skin.opacity});
    if (drawing && show(*drawing,Color::white())) drawn_=drawing->image.string();
    if (!whole) {
        if (origin_ && clip()) pivotMarker(r,camera.apply({}),dip(8),dip(1.5f),false);
        return {};
    }
    const auto area=crop(*whole);
    const Vec2 corner{float(area.x),float(area.y)};
    const auto a=camera.apply(corner),b=camera.apply(corner+Vec2{float(area.width),float(area.height)});
    for (const auto& [width,role] : {std::pair{3.f,Role::Canvas},std::pair{1.5f,Role::Selection}})
        outline(r,{a,Vec2{b.x,a.y},b,Vec2{a.x,b.y}},dip(width),ink(role));
    for (const auto& h : handles()) handleBox(r,camera.apply(h.point),dip(handlePixels),dip(1),ink(Role::Selection));
    pivotMarker(r,camera.apply(corner+pivot_.value_or(whole->pivot)),dip(8),dip(1.5f),pivotHot_ || drag_==Drag::Pivot);
    return {};
}
std::vector<AnimationPanel::Handle> AnimationPanel::handles() const
{
    std::vector<Handle> out;
    const auto* one=edited();
    if (!one || !canModifyEntries()) return out;
    const auto r=crop(*one);
    for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x) if (x || y)
        out.push_back({{float(r.x)+float(r.width)*float(x+1)*.5f,float(r.y)+float(r.height)*float(y+1)*.5f},x,y});
    return out;
}
wxString AnimationPanel::describe(const std::string& key) const
{
    auto problem=[](const std::string& defect) { return defect.empty() ? wxString() : "    "+text(defect); };
    if (key==animationAliases) return "The spritesheets that the clips of this animation use.";
    if (const auto* entry=alias(key))
        return text(entry->name+"    "+entry->path+"    Used by "+counted(entry->uses,"exposure","exposures"))+problem(entry->defect);
    if (const auto* e=view_.exposure(key)) {
        auto out=text(e->title()+"    Exposure "+std::to_string(e->index+1)+"    Hold "+std::to_string(e->hold)+"    From frame "+std::to_string(e->start));
        if (e->drawing) out+=text("    Pivot "+number(e->drawing->pivot.x)+", "+number(e->drawing->pivot.y));
        return out+problem(e->defect);
    }
    const auto* entry=view_.owner(key);
    if (!entry) return {};
    if (const auto* event=view_.event(key)) {
        auto out="Event "+text(event->name);
        if (event->frame) {
            out+="    Frame "+std::to_string(*event->frame)+(*event->frame==entry->length ? ", the end of the clip" : "");
            if (entry->fps) out+="    "+text(secondsText(*event->frame,*entry->fps));
            const auto shared=sharedFrame(entry->events,event->index);
            if (shared.size()>1) out+=wxString::Format("    %d of %zu on this frame",int(std::ranges::find(shared,event->index)-shared.begin())+1,shared.size());
        }
        return out+problem(event->defect);
    }
    auto out=text(entry->name);
    if (entry->fps) out+=wxString::Format("    %d FPS",*entry->fps);
    if (entry->loop) out+=*entry->loop ? ", loops" : ", plays once";
    if (entry->exposures.empty()) return out+"    No exposures yet"+problem(entry->defect);
    return out+"    "+text(counted(entry->exposures.size(),"exposure","exposures"))+", "+lengthOf(*entry)+problem(entry->defect);
}
void AnimationPanel::showStatus()
{
    if (!status_) return;
    const auto* current=clip();
    const auto* exposure=shown();
    wxString out;
    if (failed_) out=text("Design unavailable. "+failure_);
    else if (!view_.readable) out="Repair this animation in JSON.";
    else if (crop_) out=wxString::Format("%d, %d    %d x %d",crop_->x,crop_->y,crop_->width,crop_->height);
    else if (pivot_) out=text("Pivot "+number(pivot_->x)+", "+number(pivot_->y));
    else if (const auto events=marked(); events.size()>1) out=wxString::Format("%zu events",events.size());
    else if (selected_.size()>1) {
        std::uint64_t held=0;
        for (int i : chosen()) held+=current->exposures[std::size_t(i)].hold;
        out=wxString::Format("%zu exposures",selected_.size())+text(", "+counted(held,"timeline frame","timeline frames"));
    } else if (!selected_.empty()) out=describe(primary());
    else if (!current) out="Add a clip to start.";
    else out=describe(current->key);
    if (!failed_ && exposure) {
        if (!exposure->drawing && (exposure->defect.empty() || single()!=exposure)) out+="    "+text(exposure->defect.empty() ? "The drawing of "+exposure->title()+" is unavailable." : exposure->defect);
        else if (!exposure->drawing) {} // Described already.
        else if (const auto image=exposure->drawing->image.string(); art_->blockedImages.contains(image))
            out+="    The image exceeds the 256 MiB preview budget.";
        else if (const auto asset=art_->assets.find(image); asset!=art_->assets.end() && !asset->second.error.empty())
            out+="    "+text(asset->second.error);
    }
    if (const auto& passed=playback_.passed(); !failed_ && !passed.empty()) {
        // First, because there is not always room for everything.
        wxString recent;
        for (std::size_t i=passed.size()-std::min<std::size_t>(passed.size(),3);i<passed.size();++i)
            recent+=(recent.empty() ? "Passed " : ", ")+text(passed[i].event.name)+" at "+std::to_string(passed[i].event.frame);
        out=recent+"    "+out;
    }
    if (!failed_ && follow_) out+="    Events follow exposures.";
    if (!failed_ && onionCut_) out+="    Some onion skins exceed the 256 MiB preview budget.";
    // The buttons may be in the menu of a narrow window.
    const auto speed=playback_.speed();
    if (!failed_ && (playback_.limited() || speed!=animation::playbackSpeedOne)) {
        out+="    Preview:";
        if (playback_.limited()) out+=" frames "+std::to_string(playback_.range().start)+" to "+std::to_string(playback_.range().end-1);
        if (speed!=animation::playbackSpeedOne) out+=wxString::Format(" at %.3gx",animation::playbackSpeedValue(speed));
    }
    if (status_->GetLabelText()!=out) status_->SetLabelText(out);
}
wxString AnimationPanel::properties() const
{
    const auto info=describe(primary());
    return info.empty() ? text(doc_->path) : info;
}
void AnimationPanel::refresh()
{
    if (!canvas_ || !status_) return;
    originButton_->SetValue(origin_);
    originButton_->Enable(!edited());
    onionButton_->SetValue(onion_.on);
    onionButton_->Enable(!edited());
    followButton_->SetValue(follow_);
    const auto* one=single();
    editButton_->SetValue(edited()!=nullptr);
    editButton_->Enable(one && one->standalone() && !imageSize(one->image).isEmpty());
    showLane();
    wxArrayString names;
    int active=wxNOT_FOUND;
    for (const auto& entry : view_.clips) {
        if (entry.name==clip_) active=int(names.size());
        names.Add(text(entry.name));
    }
    if (choice_->GetStrings()!=names) choice_->Set(names);
    choice_->SetSelection(active);
    choice_->Enable(!names.empty());
    if (actions_->show(commands(),[this](const Command&) {
            return wxString(readOnly_ ? "Document is read-only" : "Unavailable for this selection");
        })) layoutRows();
    showStatus();
    canvas_->Refresh(false);
}
std::vector<Problem> AnimationPanel::diagnostics() const
{
    std::vector<Problem> out;
    auto add=[&](const std::string& message,const std::string& pointer,Severity severity) {
        Problem p{doc_->path,"Design: "+message,pointer};
        p.severity=severity;
        p.revision=shown_;
        out.push_back(std::move(p));
    };
    if (failed_) add(failure_,{},Severity::Warning);
    for (const auto& issue : view_.issues) add(issue.message,issue.key,Severity::Error);
    for (const auto& image : art_->blockedImages) add(image+" exceeds the 256 MiB preview texture budget.",{},Severity::Warning);
    for (const auto& [image,asset] : art_->assets) if (!asset.error.empty()) add(image+": "+asset.error,{},Severity::Warning);
    return out;
}

// --- Input ----------------------------------------------------------------------------------
void AnimationPanel::bindInput()
{
    if (failed_) return;
    canvas_->Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent&) {
        cancel();
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
        refresh();
    });
    canvas_->Bind(wxEVT_LEFT_DOWN,&AnimationPanel::down,this);
    canvas_->Bind(wxEVT_MIDDLE_DOWN,&AnimationPanel::down,this);
    canvas_->Bind(wxEVT_MOTION,&AnimationPanel::motion,this);
    for (const auto& type : {wxEVT_LEFT_UP,wxEVT_MIDDLE_UP}) canvas_->Bind(type,[this](wxMouseEvent& e) { motion(e); up(); });
    canvas_->Bind(wxEVT_LEAVE_WINDOW,[this](wxMouseEvent& e) {
        if (drag_==Drag::None) { hot_.reset(); pivotHot_=false; canvas_->Refresh(false); }
        e.Skip();
    });
    canvas_->Bind(wxEVT_KEY_DOWN,&AnimationPanel::key,this);
    canvas_->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); e.Skip(); });
    canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); });
    canvas_->Bind(wxEVT_MOUSEWHEEL,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (drag_!=Drag::None || !cursor || !wheelNavigation(e,camera_,*cursor,dip(1))) return;
        fit_=false;
        refresh();
    });
    canvas_->Bind(wxEVT_MAGNIFY,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (drag_!=Drag::None || !cursor) return;
        fit_=false;
        camera_.magnify(std::max(.1f,1+e.GetMagnification()),*cursor);
        refresh();
    });
}
void AnimationPanel::editImage(bool on)
{
    cancel();
    if (on) pause();
    editing_=on;
    showSelection();
    refresh();
}
void AnimationPanel::hover(wxPoint point)
{
    const auto before=std::pair{pivotHot_,hot_.has_value()};
    hot_.reset();
    pivotHot_=false;
    wxStockCursor cursor=wxCURSOR_ARROW;
    const auto* one=edited();
    const auto at=canvasPoint(*canvas_,point);
    if (one && at && canModifyEntries()) {
        const auto camera=camera_.view();
        const auto r=crop(*one);
        pivotHot_=length(camera.apply(Vec2{float(r.x),float(r.y)}+one->pivot)-*at)<=double(dip(grabPixels));
        double best=double(dip(grabPixels));
        // The pivot wins within its marker, also in a corner.
        if (!pivotHot_) for (const auto& h : handles())
            if (const double d=length(camera.apply(h.point)-*at); d<=best) { best=d; hot_=h; }
        if (pivotHot_) cursor=wxCURSOR_CROSS;
        else if (hot_) cursor=!hot_->y ? wxCURSOR_SIZEWE : !hot_->x ? wxCURSOR_SIZENS : hot_->x==hot_->y ? wxCURSOR_SIZENWSE : wxCURSOR_SIZENESW;
    }
    canvas_->SetCursor(wxCursor(cursor));
    if (before!=std::pair{pivotHot_,hot_.has_value()}) canvas_->Refresh(false);
}
void AnimationPanel::down(wxMouseEvent& event)
{
    canvas_->SetFocus();
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (failed_ || drag_!=Drag::None || !cursor || shown_!=sourceRevision(doc_->text)) return;
    hover(event.GetPosition());
    grabbed_=*cursor;
    start_=camera_.document(*cursor);
    drag_=Drag::Pan;
    if (const auto* one=edited(); one && canModifyEntries() && event.LeftDown()) {
        const auto r=crop(*one);
        const auto size=imageSize(one->image);
        if (pivotHot_) drag_=Drag::Pivot;
        else if (hot_) { drag_=Drag::Resize; grip_=*hot_; }
        // A rectangle that covers the image cannot move. The view does instead.
        else if (Extent2D{r.width,r.height}!=size && start_.x>=float(r.x) && start_.y>=float(r.y) &&
                 start_.x<float(r.x+r.width) && start_.y<float(r.y+r.height)) drag_=Drag::Move;
    }
    canvas_->CaptureMouse();
}
void AnimationPanel::motion(wxMouseEvent& event)
{
    if (drag_==Drag::None) { hover(event.GetPosition()); return; }
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    const auto* one=edited();
    if (!cursor || (drag_!=Drag::Pan && (!one || shown_!=sourceRevision(doc_->text)))) { cancel(); return; }
    const auto at=camera_.document(*cursor);
    if (drag_==Drag::Pan) {
        if (*cursor==grabbed_) return;
        fit_=false;
        camera_.pan(*cursor-grabbed_);
        grabbed_=*cursor;
    } else if (drag_==Drag::Pivot) {
        // Whole pixel edges. Shift allows the middle of a pixel.
        const float steps=event.ShiftDown() ? 2.f : 1.f;
        const auto moved=one->pivot+(at-start_);
        pivot_=at==start_ ? one->pivot : Vec2{std::round(moved.x*steps)/steps,std::round(moved.y*steps)/steps};
    } else {
        const auto size=imageSize(one->image);
        auto r=one->source.value_or(RectI{0,0,size.width,size.height});
        const int dx=nearest(at.x-start_.x),dy=nearest(at.y-start_.y);
        if (drag_==Drag::Resize) crop_=dx || dy ? resized(r,grip_.x,grip_.y,dx,dy,size) : r;
        else {
            r.x=std::clamp(r.x+dx,0,std::max(0,size.width-r.width));
            r.y=std::clamp(r.y+dy,0,std::max(0,size.height-r.height));
            crop_=r;
        }
    }
    showStatus();
    canvas_->Refresh(false);
}
void AnimationPanel::up()
{
    const auto* one=edited();
    const auto area=crop_;
    const auto pivot=pivot_;
    const bool edit=one && drag_!=Drag::Pan && drag_!=Drag::None;
    cancel();
    if (!edit) return;
    const int index=one->index;
    const auto name=clip_;
    if (pivot && *pivot!=one->pivot) apply([&](AnimationEdit& e) { return e.setPivot(name,{index},pivot->x,pivot->y); });
    else if (const auto size=imageSize(one->image); area && *area!=one->source.value_or(RectI{0,0,size.width,size.height}))
        apply([&](AnimationEdit& e) { return e.setSource(name,index,*area); });
    refresh();
}
// From Project Explorer, whose row is the clip also while exposures are selected.
bool AnimationPanel::treeKey(int key, bool command)
{
    if (selected_.empty()) return false;
    const bool writable=canModifyEntries();
    if (key==WXK_DELETE || key==WXK_BACK) { if (writable) removeEntry(); return true; }
    if (key==WXK_F2) { if (writable) renameEntry(); return true; }
    if (command && key=='D') { if (writable) duplicateClip(); return true; }
    return false;
}
void AnimationPanel::key(wxKeyEvent& event)
{
    const auto k=event.GetKeyCode();
    const auto* current=clip();
    const auto exposures=chosen();
    if (k==WXK_ESCAPE) {
        if (drag_!=Drag::None) { cancel(); showStatus(); }
        else choose(exposures.empty() && marked().empty() ? Keys{} : Keys{current->key});
        return;
    }
    if (drag_!=Drag::None) { event.Skip(); return; }
    const bool writable=canModifyEntries();
    // On the strip the arrows always select.
    if (edited() && event.GetEventObject()!=lane_ && !event.CmdDown() && !event.AltDown() && (k==WXK_LEFT || k==WXK_RIGHT || k==WXK_UP || k==WXK_DOWN)) {
        const float by=event.ShiftDown() ? 10.f : 1.f;
        nudge({k==WXK_LEFT ? -by : k==WXK_RIGHT ? by : 0.f,k==WXK_UP ? -by : k==WXK_DOWN ? by : 0.f});
        return;
    }
    if (timelineBar_->key(event) || lane_->navigate(event) || eventKey(event)) return;
    if (current && !current->exposures.empty() && !event.CmdDown() && (k==WXK_LEFT || k==WXK_RIGHT || k==WXK_HOME || k==WXK_END)) {
        const bool back=k==WXK_LEFT || k==WXK_HOME;
        if (event.AltDown()) { if (writable) moveBy(back ? -1 : 1); return; }
        const int last=int(current->exposures.size())-1;
        const int from=exposures.empty() ? (back ? 1 : -1) : back ? *exposures.begin() : *exposures.rbegin();
        const int to=k==WXK_HOME ? 0 : k==WXK_END ? last : std::clamp(from+(back ? -1 : 1),0,last);
        // Shift adds everything in between.
        Indices next{to};
        if (event.ShiftDown()) {
            next=exposures;
            for (int i=std::min(from,to);i<=std::max(from,to);++i) if (i>=0 && i<=last) next.insert(i);
        }
        playback_.seek(current->exposures[std::size_t(to)].start);
        choose(keysOf(next));
        return;
    }
    if (!exposures.empty()) {
        if (k==WXK_DELETE || k==WXK_BACK) { if (writable) removeExposures(); return; }
        if (event.CmdDown() && k=='D') {
            arrange([&](AnimationEdit& edit,const std::string& name) { return edit.duplicate(name,exposures); });
            return;
        }
        event.Skip();
        return;
    }
    if (!treeKey(k,event.CmdDown())) event.Skip();
}

// --- Commands -------------------------------------------------------------------------------
void AnimationPanel::warn(const std::string& message)
{
    wxMessageBox(text(message),clipWords.title,wxOK | wxICON_WARNING,this);
}
bool AnimationPanel::apply(const Change& change, const std::optional<Keys>& next)
{
    if (!canModifyEntries()) return false;
    AnimationEdit edit(owner_,doc_,sheets_);
    edit.eventsFollow=follow_;
    if (auto done=change(edit); !done) { warn(done.error().message); return false; }
    if (!edit.displaced().empty()) {
        const auto fix=askDisplaced(this,edit.displaced());
        if (!fix) { refresh(); return false; }
        if (auto done=edit.settleEvents(*fix); !done) { warn(done.error().message); return false; }
    }
    NameResolution how;
    const auto lost=edit.removed();
    std::vector<std::string> remaining;
    // An unfinished clip cannot take the place of one that the game plays.
    if (!lost.empty()) for (const auto& entry : view_.clips)
        if (!std::ranges::binary_search(lost,entry.name) && !entry.exposures.empty()) remaining.push_back(entry.name);
    if (!settleReferences(this,clipWords,lost,edit.affected(owner_),std::move(remaining),how)) { refresh(); return false; }
    if (auto done=edit.commit(owner_,how); !done) { warn(done.error().message); refresh(); return false; }
    owner_.validate();
    sync(readOnly_);
    if (next) {
        selected_=*next;
        std::erase_if(selected_,[&](const auto& key) { return !known(key); });
        showSelection();
        refresh();
    }
    ++generation_;
    changed_();
    picked_();
    return true;
}
bool AnimationPanel::arrange(const std::function<Result<Indices>(AnimationEdit&,const std::string&)>& change, bool events)
{
    const auto name=clip_;
    std::optional<Keys> next;
    return apply([&](AnimationEdit& edit)->Status {
        auto placed=change(edit,name);
        if (!placed) return std::unexpected(placed.error());
        next=events ? eventKeys(*placed) : keysOf(*placed);
        return {};
    },next);
}
int AnimationPanel::insertion() const
{
    const auto exposures=chosen();
    const auto* current=clip();
    return !exposures.empty() ? *exposures.rbegin()+1 : current ? int(current->exposures.size()) : 0;
}
bool AnimationPanel::insert(const std::vector<Artwork2D>& artwork, int at, int hold)
{
    return arrange([&](AnimationEdit& edit,const std::string& name) { return edit.insert(name,at,artwork,hold); });
}
void AnimationPanel::addArtwork(const std::string& start, int at)
{
    if (!canModifyEntries() || !clip()) return;
    std::vector<std::string> used;
    for (const auto& entry : view_.aliases) used.push_back(entry.path);
    // Continue with the artwork of the exposure before it.
    const auto& exposures=clip()->exposures;
    const int before=(at<0 ? insertion() : at)-1;
    const auto* one=before>=0 ? &exposures[std::size_t(before)] : nullptr;
    const auto artwork=chooseArtwork(this,owner_,*sheets_,!start.empty() ? start : one ? (one->standalone() ? one->image : one->sheet) : "",used,true);
    if (artwork) insert(artwork->items,at<0 ? insertion() : at,artwork->hold);
}
void AnimationPanel::replaceArtwork()
{
    const auto exposures=chosen();
    if (!canModifyEntries() || exposures.empty()) return;
    std::vector<std::string> used;
    for (const auto& entry : view_.aliases) used.push_back(entry.path);
    const auto& first=clip()->exposures[std::size_t(*exposures.begin())];
    const auto artwork=chooseArtwork(this,owner_,*sheets_,first.standalone() ? first.image : first.sheet,used,false);
    if (artwork && !artwork->items.empty())
        apply([&,name=clip_](AnimationEdit& edit) { return edit.replaceArtwork(name,exposures,artwork->items.front()); });
}
void AnimationPanel::removeExposures()
{
    const auto exposures=chosen();
    if (exposures.empty()) return;
    // The exposure that takes the place of the first one, or else the last one that is left.
    const int left=int(clip()->exposures.size()-exposures.size());
    const auto next=left ? keysOf({std::min(*exposures.begin(),left-1)}) : Keys{clip()->key};
    apply([&,name=clip_](AnimationEdit& edit) { return edit.remove(name,exposures); },next);
}
void AnimationPanel::setHold(const Indices& exposures, int hold)
{
    apply([&,name=clip_](AnimationEdit& edit) { return edit.setHold(name,exposures,hold); },keysOf(exposures));
}
void AnimationPanel::moveBy(int step)
{
    const auto exposures=chosen();
    if (exposures.empty()) return;
    const int to=step<0 ? *exposures.begin()-1 : *exposures.rbegin()+2;
    if (to<0 || to>int(clip()->exposures.size())) return;
    arrange([&](AnimationEdit& edit,const std::string& name) { return edit.move(name,exposures,to); });
}
void AnimationPanel::nudge(Vec2 step)
{
    const auto* one=edited();
    if (!one) return;
    const auto at=one->pivot+step;
    apply([&,name=clip_,index=one->index](AnimationEdit& edit) { return edit.setPivot(name,{index},at.x,at.y); });
}
void AnimationPanel::openSprite()
{
    const auto* one=single();
    if (!one || one->sheet.empty() || !openPart) return;
    const auto sheet=sheets_->find(owner_,one->sheet);
    const auto* sprite=sheet ? sheet->named(one->sprite) : nullptr;
    openPart(one->sheet,sprite ? sprite->key : "");
}
void AnimationPanel::addEvent(std::uint64_t at)
{
    const auto* current=clip();
    if (!canModifyEntries() || !current) return;
    pause();
    // Most clips repeat one event, such as the steps of a walk.
    const auto names=eventNames(view_);
    const auto wanted=askEvent(this,view_,current->rules(),{names.empty() ? "" : names.front(),at});
    if (wanted) arrange([&](AnimationEdit& edit,const std::string& name) { return edit.addEvent(name,wanted->frame,wanted->name); },true);
}
void AnimationPanel::renameEvents()
{
    const auto events=marked();
    const auto* current=clip();
    if (!canModifyEntries() || events.empty()) return;
    const auto old=current->events[std::size_t(*events.begin())].name;
    const auto wanted=askEvent(this,view_,current->rules(),{old,0},true);
    if (wanted) apply([&,name=clip_](AnimationEdit& edit) { return edit.renameEvents(name,events,wanted->name); },eventKeys(events));
}
void AnimationPanel::duplicateEvents()
{
    const auto events=marked();
    arrange([&](AnimationEdit& edit,const std::string& name) { return edit.duplicateEvents(name,events,frame()); },true);
}
void AnimationPanel::removeEvents()
{
    const auto events=marked();
    apply([&,name=clip_](AnimationEdit& edit) { return edit.removeEvents(name,events); },Keys{clipKey(clip_)});
}
void AnimationPanel::orderEvent(int step)
{
    const auto events=marked();
    if (events.size()==1) arrange([&](AnimationEdit& edit,const std::string& name) { return edit.orderEvent(name,*events.begin(),step); },true);
}
void AnimationPanel::nudgeEvents(int by)
{
    const auto events=marked();
    const auto rules=clip()->rules();
    // At an end of the clip nothing happens.
    for (int i : events) if (const auto at=clip()->events[std::size_t(i)].frame; at && (by<0 ? !*at : !rules.allows(std::uint64_t(*at)+1))) return;
    arrange([&](AnimationEdit& edit,const std::string& name) { return edit.moveEvents(name,events,by); },true);
}
bool AnimationPanel::eventKey(const wxKeyEvent& event)
{
    const auto events=marked();
    if (events.empty()) return false;
    const auto k=event.GetKeyCode();
    const bool writable=canModifyEntries();
    if (k==WXK_DELETE || k==WXK_BACK) { if (writable) removeEvents(); return true; }
    if (k==WXK_F2) { renameEvents(); return true; }
    if (event.CmdDown()) {
        if (k!='D') return false;
        if (writable) duplicateEvents();
        return true;
    }
    if (k!=WXK_LEFT && k!=WXK_RIGHT && k!=WXK_HOME && k!=WXK_END) return false;
    const bool back=k==WXK_LEFT || k==WXK_HOME;
    if (event.AltDown()) { if (writable) nudgeEvents(back ? -1 : 1); return true; }
    // Through the events in the order in which they happen.
    const auto order=timelineOrder(clip()->events);
    std::vector<int> places;
    for (int i=0;i<int(order.size());++i) if (events.contains(order[std::size_t(i)])) places.push_back(i);
    const int last=int(order.size())-1;
    const int to=k==WXK_HOME ? 0 : k==WXK_END ? last : std::clamp(back ? places.front()-1 : places.back()+1,0,last);
    Indices next{order[std::size_t(to)]};
    if (event.ShiftDown()) for (int i=std::min(to,places.front());i<=std::max(to,places.back());++i) next.insert(order[std::size_t(i)]);
    if (const auto at=clip()->events[std::size_t(order[std::size_t(to)])].frame) seek(*at);
    choose(eventKeys(next));
    return true;
}
void AnimationPanel::transfer(bool paste)
{
    if (!copiedExposures) return;
    if (!paste) {
        if (chosen().empty()) return;
        auto copied=copyExposures(owner_,doc_->path,clip_,chosen());
        if (copied) *copiedExposures=std::move(*copied);
        else warn(copied.error().message);
    } else if (canModifyEntries() && clip() && !copiedExposures->items.empty()) {
        const auto copied=*copiedExposures;
        arrange([&,at=insertion()](AnimationEdit& edit,const std::string& name) { return edit.paste(name,at,copied); });
    }
    refresh();
}
bool AnimationPanel::selectAll()
{
    const auto* current=clip();
    if (!current) return false;
    Keys all;
    if (!marked().empty()) {
        for (const auto& event : current->events) all.insert(event.key);
        choose(std::move(all));
        return true;
    }
    if (current->exposures.empty()) return false;
    for (const auto& exposure : current->exposures) all.insert(exposure.key);
    choose(std::move(all));
    return true;
}
void AnimationPanel::addClip()
{
    if (!canModifyEntries()) return;
    if (const auto wanted=askClip(this,view_))
        apply([&](AnimationEdit& edit) { return edit.addClip(wanted->name,wanted->fps,wanted->loop); },Keys{clipKey(wanted->name)});
}
void AnimationPanel::renameEntry()
{
    const auto key=primary();
    const auto* entry=alias(key);
    const auto* owner=view_.owner(key);
    if (!entry && !owner) return;
    const auto old=entry ? entry->name : owner->name;
    const auto next=utf8(wxGetTextFromUser(entry ? "Spritesheet name in this animation" : "Clip name",
                                           entry ? "Rename Spritesheet" : "Rename Clip",text(old),this));
    if (!next.empty() && next!=old) rename(key,next);
}
bool AnimationPanel::rename(const std::string& key, const std::string& next)
{
    if (const auto* entry=alias(key))
        return apply([name=entry->name,next](AnimationEdit& edit) { return edit.renameAlias(name,next); },
                     Keys{std::string(animationAliases)+"/"+next});
    const auto* owner=view_.owner(key);
    return owner && apply([name=owner->name,next](AnimationEdit& edit) { return edit.renameClip(name,next); },Keys{clipKey(next)});
}
void AnimationPanel::duplicateClip()
{
    const auto* owner=view_.owner(primary());
    if (!owner) return;
    const auto name=owner->name,next=freeName(name,[&](const auto& n) { return view_.clip(n)!=nullptr; });
    apply([&](AnimationEdit& edit) { return edit.duplicateClip(name,next); },Keys{clipKey(next)});
}
void AnimationPanel::removeEntry()
{
    const auto key=primary();
    if (const auto* entry=alias(key)) {
        const auto name=entry->name;
        std::string replacement;
        if (entry->uses) {
            const auto chosen=askReplacement(this,view_,*entry);
            if (!chosen) return;
            replacement=*chosen;
        }
        apply([&](AnimationEdit& edit) { return edit.removeAlias(name,replacement); },Keys{std::string(animationAliases)});
    } else if (const auto* owner=view_.owner(key))
        apply([name=owner->name](AnimationEdit& edit) { return edit.removeClip(name); },Keys{});
}
void AnimationPanel::addSheet(std::string sheet)
{
    if (!canModifyEntries()) return;
    if (sheet.empty()) {
        const auto choices=owner_.choices(Kind::Sheet);
        if (choices.empty()) { warn("This project has no spritesheets yet. Create one with New Resource first."); return; }
        const auto picked=pickResource(this,choices,"Add Spritesheet");
        if (!picked) return;
        sheet=*picked;
    }
    const auto used=std::ranges::find(view_.aliases,sheet,&AnimationAlias::path);
    if (used!=view_.aliases.end() && wxMessageBox("This animation already uses this spritesheet as "+text(used->name)+
            ". Add it again under another name?",clipWords.title,wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,this)!=wxYES) {
        choose({used->key});
        return;
    }
    const auto name=freeAlias(view_,sheet);
    apply([&](AnimationEdit& edit) { return edit.addAlias(name,sheet); },Keys{std::string(animationAliases)+"/"+name});
}
void AnimationPanel::replaceSheet()
{
    const auto* entry=alias(primary());
    if (!entry) return;
    const auto name=entry->name;
    if (const auto sheet=pickResource(this,owner_.choices(Kind::Sheet),"Use Another Spritesheet"))
        apply([&](AnimationEdit& edit) { return edit.setAlias(name,*sheet); });
}
Commands AnimationPanel::commands()
{
    Commands out;
    const bool writable=canModifyEntries();
    auto add=[&](const wxString& label,const wxString& section,std::function<void()> run) {
        out.push_back({label,std::move(run),writable,section});
    };
    const auto key=primary();
    const auto* sheet=alias(key);
    const auto* owner=view_.owner(key);
    const auto picked=chosen();
    const auto* current=clip();
    auto split=[&] {
        add("Split at Playhead","exposure",[this] {
            arrange([&](AnimationEdit& edit,const std::string& name) { return edit.split(name,std::uint32_t(frame())); });
        });
        // That needs a place inside an exposure.
        const auto* now=current->at(frame());
        out.back().enabled=writable && now && frame()>now->start;
    };
    auto event=[&] {
        add("Add Event...","event",[this] { addEvent(frame()); });
        out.back().enabled=writable && current->length;
    };
    if (const auto events=marked(); !events.empty()) {
        event();
        add("Rename...","event",[this] { renameEvents(); });
        add("Duplicate at Playhead","event",[this] { duplicateEvents(); });
        if (events.size()==1) {
            const auto shared=sharedFrame(current->events,*events.begin());
            if (shared.size()>1) {
                add("Happens Earlier","order",[this] { orderEvent(-1); });
                out.back().enabled=writable && *events.begin()!=shared.front();
                add("Happens Later","order",[this] { orderEvent(1); });
                out.back().enabled=writable && *events.begin()!=shared.back();
            }
        }
        add("Remove","remove",[this] { removeEvents(); });
        out.push_back({"Select Clip",[this,k=current->key] { choose({k}); },true,"view"});
        return out;
    }
    if (!picked.empty()) {
        // A command reads the selection when it runs.
        const auto* one=single();
        const bool own=std::ranges::all_of(picked,[&](int i) { return current->exposures[std::size_t(i)].standalone(); });
        add("Add Artwork...","artwork",[this] { addArtwork(); });
        add("Replace Artwork...","artwork",[this] { replaceArtwork(); });
        if (one && !one->sheet.empty()) out.push_back({"Edit Sprite",[this] { openSprite(); },owner_.index().contains(one->sheet),"artwork"});
        add("Duplicate","exposure",[this] {
            arrange([&](AnimationEdit& edit,const std::string& name) { return edit.duplicate(name,chosen()); });
        });
        split();
        add("Move Earlier","exposure",[this] { moveBy(-1); });
        out.back().enabled=writable && *picked.begin()>0;
        add("Move Later","exposure",[this] { moveBy(1); });
        out.back().enabled=writable && *picked.rbegin()+1<int(current->exposures.size());
        add("Remove","exposure",[this] { removeExposures(); });
        event();
        out.push_back({"Copy",[this] { transfer(false); },true,"clipboard"});
        add("Paste","clipboard",[this] { transfer(true); });
        out.back().enabled=writable && copiedExposures && !copiedExposures->items.empty();
        if (own) {
            for (const auto& [label,fraction] : {std::pair{"Pivot Top Left",Vec2{0,0}},std::pair{"Pivot Centre",Vec2{.5f,.5f}},
                                                 std::pair{"Pivot Bottom Centre",bottomCentre}})
                add(label,"pivot",[this,at=fraction] { apply([&](AnimationEdit& edit) { return edit.presetPivot(clip_,chosen(),at); }); });
            if (one && one->source) add("Use Whole Image","pivot",[this] {
                if (const auto* only=single()) apply([&,index=only->index](AnimationEdit& edit) { return edit.setSource(clip_,index,{}); });
            });
        }
        out.push_back({"Select Clip",[this,k=current->key] { choose({k}); },true,"view"});
        return out;
    }
    if (current && !sheet) {
        add("Add Artwork...","artwork",[this] { addArtwork(); });
        if (!current->exposures.empty()) { split(); event(); }
        if (copiedExposures && !copiedExposures->items.empty()) add("Paste","artwork",[this] { transfer(true); });
    }
    add("Add Clip...","add",[this] { addClip(); });
    add("Add Spritesheet...","add",[this] { addSheet(); });
    if (owner || sheet) add("Rename...","entry",[this] { renameEntry(); });
    if (owner) {
        add("Duplicate","entry",[this] { duplicateClip(); });
        add("Remove Clip...","entry",[this] { removeEntry(); });
    }
    if (sheet) {
        out.push_back({"Open Spritesheet",[this,path=sheet->path] { if (openAsset) openAsset(path); },
                       owner_.index().contains(sheet->path),"entry"});
        add("Use Another...","entry",[this] { replaceSheet(); });
        add("Remove...","entry",[this] { removeEntry(); });
    }
    return out;
}
void AnimationPanel::menu(wxMenu& target, std::string)
{
    wxString section;
    for (const auto& command : commands()) {
        if (!section.empty() && section!=command.section) target.AppendSeparator();
        section=command.section;
        command.append(target);
    }
}
bool AnimationPanel::drop(const std::string& path, wxPoint screen, std::uint64_t revision)
{
    auto over=[&](wxWindow* window) {
        return window->IsShownOnScreen() && window->GetClientRect().Contains(window->ScreenToClient(screen));
    };
    const bool lane=over(lane_);
    if (!lane && !over(canvas_)) return false;
    const auto kind=classify(path);
    if (kind!=Kind::Sheet && kind!=Kind::Image) warn("Drop a spritesheet or a PNG image.");
    else if (!canModifyEntries() || revision!=owner_.revision()) warn("Drop unavailable. Refresh the project and try again.");
    else if (!clip()) {
        if (kind==Kind::Sheet) addSheet(path);
        else warn("Add a clip first.");
    } else {
        const int at=lane ? lane_->boundary(lane_->ScreenToClient(screen)) : insertion();
        if (kind==Kind::Sheet) addArtwork(path,at);
        else insert({wholeImage(owner_,path,bottomCentre)},at,1);
    }
    return true;
}

// --- Properties -----------------------------------------------------------------------------
void AnimationPanel::inspectExposures(Inspector& form, const Fixed& fixed, const Indices& picked) const
{
    const auto& exposures=clip()->exposures;
    const auto& first=exposures[std::size_t(*picked.begin())];
    const bool one=picked.size()==1;
    const bool own=std::ranges::all_of(picked,[&](int i) { return exposures[std::size_t(i)].standalone(); });
    // Values that cannot be used are shown as they are written.
    auto written=[&](const Exposure& e,const char* name,std::size_t i,const std::string& value) {
        const auto* part=view_.part(e.key+name,i);
        return part ? part->text : value;
    };
    auto field=[&](const char* name,const wxString& label,const std::function<std::string(const Exposure&)>& read) {
        const auto value=read(first);
        const bool mixed=std::ranges::any_of(picked,[&](int i) { return read(exposures[std::size_t(i)])!=value; });
        form.defaults[name]="Missing";
        form.input(name,label,mixed ? "" : value,true,mixed);
    };
    form.heading(one ? wxString("Exposure") : wxString::Format("%zu exposures",picked.size()));
    if (one) {
        if (own) form.choice("image","Image",owner_.choices(Kind::Image),first.image);
        else {
            fixed("sprite","Sprite",text(first.sprite));
            fixed("from","Spritesheet",text(first.alias));
        }
    }
    field("hold","Hold",[&](const Exposure& e) { return written(e,"/hold",0,std::to_string(e.hold)); });
    if (one) {
        fixed("start","Starts at frame",text(std::to_string(first.start)));
        if (!first.defect.empty()) fixed("problem","Problem",text(first.defect));
    }
    if (own && one) {
        const auto r=crop(first);
        form.heading("Source rectangle");
        std::size_t i=0;
        for (const auto& [name,label,value] : {std::tuple{"x","X",r.x},std::tuple{"y","Y",r.y},std::tuple{"w","Width",r.width},std::tuple{"h","Height",r.height}})
            field(name,label,[&,at=i++,n=value](const Exposure& e) { return written(e,"/source",at,std::to_string(n)); });
    }
    if (own) {
        form.heading("Pivot");
        field("px","Pivot X",[&](const Exposure& e) { return written(e,"/pivot",0,number(e.pivot.x)); });
        field("py","Pivot Y",[&](const Exposure& e) { return written(e,"/pivot",1,number(e.pivot.y)); });
        form.defaults["preset"]="Choose...";
        form.choice("preset","Pivot preset",{"Top left","Centre","Bottom centre"});
    } else if (one && first.drawing) {
        // Shared by everything that uses the sprite. Edit Sprite opens it.
        const auto& d=*first.drawing;
        form.heading("Shared sprite");
        fixed("area","Rectangle",wxString::Format("%d, %d    %d x %d",d.source.x,d.source.y,d.source.width,d.source.height));
        fixed("pivot","Pivot",text(number(d.pivot.x)+", "+number(d.pivot.y)));
    }
}
void AnimationPanel::inspectEvents(Inspector& form, const Fixed& fixed, const Indices& picked) const
{
    const auto* current=clip();
    const auto& events=current->events;
    const auto& first=events[std::size_t(*picked.begin())];
    auto field=[&](const char* name,const wxString& label,const std::function<std::string(const ClipMark&)>& read,bool number) {
        auto written=[&](const ClipMark& e) { const auto* part=view_.part(e.key+"/"+name); return part ? part->text : read(e); };
        const auto value=written(first);
        const bool mixed=std::ranges::any_of(picked,[&](int i) { return written(events[std::size_t(i)])!=value; });
        form.defaults[name]="Missing";
        form.input(name,label,mixed ? "" : value,number,mixed);
    };
    form.heading(picked.size()==1 ? wxString("Event") : wxString::Format("%zu events",picked.size()));
    field("event","Event",[](const ClipMark& e) { return e.name; },false);
    field("frame","Timeline frame",[](const ClipMark& e) { return e.frame ? std::to_string(*e.frame) : ""; },true);
    if (picked.size()>1) return;
    if (first.frame && current->fps) fixed("time","Time",text(secondsText(*first.frame,*current->fps)));
    if (const auto shared=sharedFrame(events,first.index); shared.size()>1)
        fixed("order","Order on this frame",wxString::Format("%d of %zu",int(std::ranges::find(shared,first.index)-shared.begin())+1,shared.size()));
    if (!first.defect.empty()) fixed("problem","Problem",text(first.defect));
}
bool AnimationPanel::changeEvents(const std::string& name, const Json& value)
{
    const auto picked=marked();
    if (picked.empty()) return false;
    if (name=="event") {
        const auto word=value.is_string() ? value.get<std::string>() : std::string{};
        apply([&](AnimationEdit& edit) { return edit.renameEvents(clip_,picked,word); });
    } else if (name=="frame") {
        const double n=value.is_number() ? value.get<double>() : -1;
        if (n!=std::floor(n) || n<0 || n>double(animation::maxClipLength)) warn("Enter a whole timeline frame from 0 to "+std::to_string(clip()->rules().last())+".");
        else arrange([&](AnimationEdit& edit,const std::string& target) { return edit.setEventFrame(target,picked,std::uint64_t(n)); },true);
    }
    return true;
}
bool AnimationPanel::changeExposures(const std::string& name, const Json& value)
{
    const auto picked=chosen();
    if (picked.empty()) return false;
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    const double n=value.is_number() ? value.get<double>() : std::nan("");
    const bool whole=std::isfinite(n) && n==std::floor(n) && std::abs(n)<=double(animation::maxClipLength);
    static const std::map<std::string,std::size_t> places{{"x",0},{"y",1},{"w",2},{"h",3}};
    if (name=="image") {
        if (!word.empty()) apply([&](AnimationEdit& edit) { return edit.setImage(clip_,picked,word); });
    } else if (name=="preset") {
        const Vec2 at=word=="Centre" ? Vec2{.5f,.5f} : word=="Bottom centre" ? bottomCentre : Vec2{};
        if (!word.empty()) apply([&](AnimationEdit& edit) { return edit.presetPivot(clip_,picked,at); });
    } else if (name=="hold") {
        if (value.is_null()) setHold(picked,1); // The default.
        else if (whole) setHold(picked,int(n));
        else warn("Enter a whole number of timeline frames.");
    } else if (name=="px" || name=="py") {
        if (!std::isfinite(n) && !value.is_null()) { warn("Enter a finite number."); return true; }
        const auto at=value.is_null() ? 0.f : float(n);
        apply([&](AnimationEdit& edit) { return name=="px" ? edit.setPivot(clip_,picked,at,{}) : edit.setPivot(clip_,picked,{},at); });
    } else if (const auto at=places.find(name); at!=places.end()) {
        if (!whole) warn("Enter a whole number of pixels.");
        else apply([&](AnimationEdit& edit) { return edit.setComponent(clip_,*picked.begin(),at->second,int(n)); });
    }
    return true;
}
DesignView::ChangeField AnimationPanel::inspect(wxPropertyGrid& grid)
{
    Inspector form{grid,{},{}};
    auto fixed=[&](const char* key,const wxString& label,const wxString& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(label,key,value)));
    };
    auto problem=[&](const std::string& message) { if (!message.empty()) fixed("problem","Problem",text(message)); };
    const auto key=primary();
    if (key==animationAliases) return {};
    if (selected_.empty()) {
        form.heading("Animation");
        fixed("clips","Clips",wxString::Format("%zu",view_.clips.size()));
        fixed("spritesheets","Spritesheets",wxString::Format("%zu",view_.aliases.size()));
        if (!view_.incomplete.empty()) fixed("incomplete","Unfinished",text(view_.incomplete));
        if (!view_.issues.empty()) problem(view_.issues.front().message);
        return [](const std::string&,const wxVariant&) {};
    }
    if (const auto* entry=alias(key)) {
        form.heading("Spritesheet");
        form.input("name","Name",entry->name);
        form.choice("sheet","Resource",owner_.choices(Kind::Sheet),entry->path);
        fixed("uses","Used by",text(counted(entry->uses,"exposure","exposures")));
        problem(entry->defect);
    } else if (const auto picked=chosen(); !picked.empty()) {
        inspectExposures(form,fixed,picked);
    } else if (const auto events=marked(); !events.empty()) {
        inspectEvents(form,fixed,events);
    } else if (const auto* owner=view_.owner(key)) {
        // A value that is missing or wrong is shown as it is written.
        const auto* fps=view_.part(owner->key+"/fps");
        const auto* loop=view_.part(owner->key+"/loop");
        form.defaults["fps"]="Missing";
        form.defaults["loop"]="Choose...";
        form.heading("Clip");
        form.input("name","Name",owner->name);
        form.input("fps","Frames per second",fps ? fps->text : owner->fps ? std::to_string(*owner->fps) : "",true);
        form.choice("loop","Loop in the game",{"true","false"},loop ? loop->text : owner->loop ? (*owner->loop ? "true" : "false") : "",
                    false,true,{"Yes","No"});
        problem(owner->defect);
        form.heading("Length");
        fixed("exposures","Exposures",wxString::Format("%zu",owner->exposures.size()));
        fixed("length","Length",lengthOf(*owner));
        fixed("events","Events",wxString::Format("%zu",owner->events.size()));
    } else return {};
    return [this,readers=std::move(form.readers),key](const std::string& name,const wxVariant& value) {
        if (const auto reader=readers.find(name); reader!=readers.end()) change(key,name,reader->second(value));
    };
}
void AnimationPanel::change(const std::string& key, const std::string& name, const Json& value)
{
    if (changeExposures(name,value) || changeEvents(name,value)) return;
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    const auto* owner=view_.owner(key);
    const auto* entry=alias(key);
    if (name=="name") {
        if (word.empty()) warn("Enter a name.");
        else rename(key,word);
    } else if (name=="sheet" && entry) {
        if (!word.empty()) apply([&,target=entry->name](AnimationEdit& edit) { return edit.setAlias(target,word); });
    } else if (name=="fps" && owner) {
        const double n=value.is_number() ? value.get<double>() : 0;
        if (n!=std::floor(n) || n<animation::minClipFps || n>animation::maxClipFps) {
            warn("Enter a whole number from "+std::to_string(animation::minClipFps)+" to "+std::to_string(animation::maxClipFps)+".");
            return;
        }
        apply([&,target=owner->name](AnimationEdit& edit) { return edit.setFps(target,int(n)); });
    } else if (name=="loop" && owner && value.is_boolean())
        apply([&,target=owner->name](AnimationEdit& edit) { return edit.setLoop(target,value.get<bool>()); });
}
} // namespace kit

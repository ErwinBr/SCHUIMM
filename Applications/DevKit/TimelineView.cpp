#include "TimelineView.h"
#include "Design.h"
#include "ToolRow.h"
#include <algorithm>
#include <cmath>
#include <wx/dcbuffer.h>
#include <wx/settings.h>

namespace kit {
using namespace schuimm::editor::visual;
namespace animation = schuimm::animation;
namespace {
constexpr int rulerHeight=22, eventsHeight=22, usualFrame=44, widestFrame=240, edgeZone=16;
}

TimelineView::TimelineView(wxWindow* parent, int laneHeight, Actions actions, EventStrip::Edits edits)
    : wxWindow(parent,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxWANTS_CHARS | wxBORDER_NONE), actions_(std::move(actions)),
      strip_(*this,scale_,std::move(edits))
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    scale_.pixels=FromDIP(usualFrame);
    bar_=new wxScrollBar(this,wxID_ANY);
    SetMinSize({-1,FromDIP(rulerHeight+eventsHeight+laneHeight)+bar_->GetBestSize().y});
    Bind(wxEVT_PAINT,[this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e) {
        e.Skip();
        // A page is filled before it has its real width, so the scale chosen for it follows the width
        // until somebody zooms or the clip changes.
        if (length_ && chosenFor_==length_) fresh_=true;
        fitScroll();
        Refresh(false);
    });
    Bind(wxEVT_LEFT_DOWN,[this](wxMouseEvent& e) {
        SetFocus();
        if (dragging()) return;
        last_=e.GetPosition();
        if (ruler().Contains(last_)) {
            if (!length_) return;
            gesture_=Gesture::Scrub;
            CaptureMouse();
            motion(last_);
        } else if (events().Contains(last_)) {
            if (strip_.press(e)) {
                gesture_=Gesture::Event;
                CaptureMouse();
            }
        } else if (press(e)) {
            gesture_=Gesture::Lane;
            CaptureMouse();
        }
        if (dragging()) edge_.Start(30);
    });
    Bind(wxEVT_LEFT_DCLICK,[this](wxMouseEvent& e) {
        if (events().Contains(e.GetPosition())) strip_.doubleClick(e.GetPosition());
        else e.Skip();
    });
    Bind(wxEVT_MOTION,[this](wxMouseEvent& e) {
        if (dragging()) motion(e.GetPosition());
        else if (events().Contains(e.GetPosition())) {
            SetCursor(wxNullCursor);
            if (const auto tip=strip_.tip(e.GetPosition()); tip!=GetToolTipText()) SetToolTip(tip);
        }
        else hover(e.GetPosition());
    });
    Bind(wxEVT_LEFT_UP,[this](wxMouseEvent& e) {
        if (!dragging()) return;
        motion(e.GetPosition());
        if (!dragging()) return; // The gesture lost its clip.
        const auto gesture=gesture_;
        end();
        if (gesture==Gesture::Lane) release();
        else if (gesture==Gesture::Event) strip_.release();
    });
    Bind(wxEVT_MOUSEWHEEL,&TimelineView::wheel,this);
    Bind(wxEVT_MAGNIFY,[this](wxMouseEvent& e) { zoomAt(std::max(.1,1.+double(e.GetMagnification())),e.GetPosition().x); });
    Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); });
    Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); Refresh(false); e.Skip(); });
    Bind(wxEVT_SET_FOCUS,[this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_KEY_DOWN,[this](wxKeyEvent& e) {
        if (e.GetKeyCode()==WXK_ESCAPE && dragging()) cancel();
        else if (e.GetKeyCode()==WXK_TAB) Navigate(e.ShiftDown() ? wxNavigationKeyEvent::IsBackward : wxNavigationKeyEvent::IsForward);
        else if (!dragging() && !navigate(e)) actions_.key(e);
    });
    // Held at an edge, a gesture scrolls on without moving the mouse.
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) { scrollOn(); },edge_.GetId());
    auto scrolled=[this](wxScrollEvent& e) {
        // The bar counts in steps, because a clip may be a million timeline frames long.
        const double width=lane().width,hidden=std::max(0.,double(length_)-scale_.visible(width));
        const int most=bar_->GetRange()-bar_->GetThumbSize();
        scale_.left=most>0 ? hidden*e.GetPosition()/most : 0;
        scale_.clamp(length_,width);
        Refresh(false);
    };
    for (const auto& type : {wxEVT_SCROLL_THUMBTRACK,wxEVT_SCROLL_CHANGED,wxEVT_SCROLL_LINEUP,wxEVT_SCROLL_LINEDOWN,wxEVT_SCROLL_PAGEUP,wxEVT_SCROLL_PAGEDOWN})
        bar_->Bind(type,scrolled);
    onAppearance(*this,[this] { Refresh(false); });
}
wxRect TimelineView::ruler() const { return {0,0,GetClientSize().x,FromDIP(rulerHeight)}; }
wxRect TimelineView::events() const { return {0,FromDIP(rulerHeight),GetClientSize().x,FromDIP(eventsHeight)}; }
wxRect TimelineView::lane() const
{
    const auto size=GetClientSize();
    const int top=FromDIP(rulerHeight)+FromDIP(eventsHeight);
    return {0,top,size.x,std::max(0,size.y-top-bar_->GetBestSize().y)};
}
void TimelineView::fitScroll()
{
    const auto area=lane();
    bar_->SetSize(0,area.y+area.height,area.width,bar_->GetBestSize().y);
    if (fresh_ && area.width>0) {
        // Short clips at the usual size. Longer ones as a whole, while that still reads well.
        const double left=chosenFor_==length_ ? scale_.left : 0;
        scale_.fit(length_,area.width,FromDIP(usualFrame));
        scale_.pixels=std::max(scale_.pixels,FromDIP(usualFrame)/8.);
        scale_.left=left;
        chosenFor_=length_;
        fresh_=!length_;
    }
    constexpr int steps=10000;
    const double whole=double(length_),visible=scale_.visible(area.width);
    scale_.clamp(length_,area.width);
    // A scale that fits exactly needs no scrolling, also after rounding.
    const bool needed=whole>visible*(1+1e-9) && area.width>0;
    const int thumb=needed ? std::clamp(int(steps*visible/whole),1,steps-1) : steps;
    bar_->SetScrollbar(needed ? int((steps-thumb)*scale_.left/(whole-visible)) : 0,thumb,steps,thumb);
    bar_->Enable(needed);
}
void TimelineView::setClip(std::uint64_t length, std::uint64_t frame)
{
    const bool went=frame!=frame_;
    length_=length;
    frame_=frame;
    fitScroll();
    if (went && !dragging()) reveal(double(frame),double(frame)+1);
    Refresh(false);
}
void TimelineView::reveal(double from, double to)
{
    scale_.reveal(from,to,length_,lane().width);
    fitScroll();
    Refresh(false);
}
std::uint64_t TimelineView::frameAt(int x) const
{
    return length_ ? std::min(std::uint64_t(std::max(0.,scale_.frame(x))),length_-1) : 0;
}
void TimelineView::go(Move move)
{
    cancel();
    if (!length_) return;
    const auto starts=boundaries();
    const auto to=moved(move,frame_,length_,starts);
    if (to!=frame_) actions_.seek(to);
    else reveal(double(to),double(to)+1);
}
void TimelineView::zoomAt(double factor, double x)
{
    if (dragging()) return;
    fresh_=false;
    chosenFor_=0;
    scale_.zoom(factor,x,length_,lane().width,FromDIP(widestFrame));
    fitScroll();
    Refresh(false);
}
void TimelineView::zoom(double factor)
{
    const double at=scale_.x(double(frame_)),width=lane().width;
    zoomAt(factor,at>=0 && at<=width ? at : width/2);
}
void TimelineView::fit()
{
    cancel();
    scale_.fit(length_,lane().width,FromDIP(widestFrame));
    fresh_=!length_;
    chosenFor_=0;
    fitScroll();
    Refresh(false);
}
void TimelineView::mark(const std::optional<Range>& range)
{
    if (range_==range) return;
    range_=range;
    Refresh(false);
}
void TimelineView::showEvents(const EventStrip::Marks* events, EventStrip::Indices selected, EventRules rules, bool writable)
{
    if (strip_.show(events,std::move(selected),rules,writable) && gesture_==Gesture::Event) cancel();
    Refresh(false);
}
void TimelineView::flash(std::vector<animation::ClipEvent> passed)
{
    if (strip_.flash(std::move(passed))) Refresh(false);
}
bool TimelineView::eventMenu(wxPoint point)
{
    if (!events().Contains(point)) return false;
    strip_.pickAt(point);
    return true;
}
bool TimelineView::navigate(const wxKeyEvent& event)
{
    if (event.CmdDown() || event.AltDown() || event.RawControlDown()) return false;
    switch (event.GetKeyCode()) {
        case ',': go(Move::PreviousFrame); return true;
        case '.': go(Move::NextFrame); return true;
        case WXK_UP: go(Move::PreviousBoundary); return true;
        case WXK_DOWN: go(Move::NextBoundary); return true;
        case '-': case WXK_NUMPAD_SUBTRACT: zoom(.8); return true;
        case '+': case '=': case WXK_NUMPAD_ADD: zoom(1.25); return true;
        default: return false;
    }
}
void TimelineView::motion(wxPoint point)
{
    last_=point;
    if (gesture_==Gesture::Lane) { drag(point); return; }
    if (gesture_==Gesture::Event) {
        if (const auto message=strip_.drag(point); !message.empty()) { say(message); Refresh(false); }
        return;
    }
    if (!length_) { cancel(); return; }
    if (const auto to=frameAt(point.x); to!=frame_) actions_.seek(to);
}
void TimelineView::scrollOn()
{
    if (!dragging() || (gesture_==Gesture::Lane && !scrolls()) || (gesture_==Gesture::Event && !strip_.moving())) return;
    const int width=lane().width,zone=FromDIP(edgeZone);
    const int beyond=last_.x<zone ? last_.x-zone : last_.x>width-zone ? last_.x-width+zone : 0;
    const double before=scale_.left;
    scale_.left+=std::clamp(beyond,-4*zone,4*zone)*.5/scale_.pixels;
    fitScroll();
    if (scale_.left!=before) motion(last_);
}
void TimelineView::end()
{
    gesture_=Gesture::None;
    edge_.Stop();
    if (HasCapture()) ReleaseMouse();
    actions_.say({});
    Refresh(false);
}
void TimelineView::cancel()
{
    if (!dragging()) return;
    const auto gesture=gesture_;
    end();
    if (gesture==Gesture::Lane) dropped();
    else if (gesture==Gesture::Event) strip_.drop();
}
void TimelineView::wheel(wxMouseEvent& event)
{
    if (dragging() || event.GetWheelDelta()<=0 || !event.GetWheelRotation()) return;
    const double steps=double(event.GetWheelRotation())/event.GetWheelDelta();
    if (event.CmdDown()) { zoomAt(std::pow(1.15,steps),event.GetPosition().x); return; }
    // The timeline has one direction, so every wheel scrolls it.
    scale_.left+=(event.GetWheelAxis()==wxMOUSE_WHEEL_HORIZONTAL ? steps : -steps)*FromDIP(40)/scale_.pixels;
    fitScroll();
    Refresh(false);
}

void TimelineView::paint()
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(colour(Role::Canvas)));
    dc.Clear();
    dc.SetFont(font(*this,Style::Body).Smaller());
    paintLane(dc,lane());
    strip_.paint(dc,events());
    paintRuler(dc);
    const int now=int(std::lround(std::clamp(scale_.x(double(frame_)),-10.,lane().width+10.)));
    if (length_) {
        const auto red=colour(Role::Error);
        dc.SetPen(wxPen(red,FromDIP(2)));
        const int bottom=lane().GetBottom(),half=FromDIP(5);
        dc.DrawLine(now+1,0,now+1,bottom);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(red));
        const wxPoint grip[]{{now+1-half,0},{now+1+half,0},{now+1+half,half},{now+1,2*half},{now+1-half,half}};
        dc.DrawPolygon(5,grip);
    }
    if (HasFocus()) {
        dc.SetPen(wxPen(colour(Role::Selection),1,wxPENSTYLE_DOT));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(0,0,lane().width,lane().GetBottom()+1);
    }
}
void TimelineView::paintRuler(wxDC& dc)
{
    const auto area=ruler();
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW)));
    dc.DrawRectangle(area);
    if (!length_) return;
    if (range_) {
        const auto edge=[&](std::uint64_t frame) { return int(std::lround(std::clamp(scale_.x(double(frame)),-10.,area.width+10.))); };
        const int from=edge(range_->start),to=edge(range_->end);
        dc.SetBrush(wxBrush(colour(Role::Selection)));
        dc.DrawRectangle(from,area.height-FromDIP(4),std::max(1,to-from),FromDIP(4));
        for (int x : {from,to-FromDIP(2)}) dc.DrawRectangle(x,0,FromDIP(2),area.height);
    }
    dc.SetPen(wxPen(colour(Role::Grid)));
    dc.SetTextForeground(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
    const int widest=dc.GetTextExtent(wxString::Format("%llu",static_cast<unsigned long long>(length_))).x+FromDIP(16);
    const auto steps=rulerSteps(scale_.pixels,widest,FromDIP(6));
    // From the last number left of the view, to the end of the clip or the view.
    for (auto at=std::uint64_t(scale_.left)/steps.label*steps.label;at<=length_;at+=steps.tick) {
        const double x=scale_.x(double(at));
        if (x>=area.width) break;
        const int place=int(std::lround(x));
        const bool numbered=at%steps.label==0;
        dc.DrawLine(place,area.height-FromDIP(numbered ? 10 : 5),place,area.height);
        // The end of the clip is not a frame.
        if (numbered && at<length_) dc.DrawText(wxString::Format("%llu",static_cast<unsigned long long>(at)),place+FromDIP(4),FromDIP(2));
    }
}

// --- Buttons --------------------------------------------------------------------------------
namespace {
constexpr auto playIcon="M7 5L19 12L7 19Z", pauseIcon="M8 5V19 M16 5V19";
constexpr double speeds[]{.1,.25,.5,1,2,4};
wxString speedText(std::uint32_t units) { return wxString::Format("%gx",std::round(animation::playbackSpeedValue(units)*1000)/1000); }
wxString number(std::uint64_t n) { return wxString::Format("%llu",static_cast<unsigned long long>(n)); }
wxString readoutText(std::uint64_t frame, const PreviewPlayback::Timing& clip)
{
    auto out="Frame "+number(frame)+" (0 to "+number(clip.length-1)+")";
    if (clip.fps>0) out+="    "+text(secondsText(frame,clip.fps));
    return out;
}
} // namespace

TimelineBar::TimelineBar(wxWindow* parent, const wxString& boundary, Playback& playback, std::function<void()> changed)
    : wxPanel(parent), playback_(playback), changed_(std::move(changed)), row_(new wxBoxSizer(wxHORIZONTAL))
{
    SetName("Timeline controls");
    auto place=[this](wxWindow* item) { row_->Add(item,0,wxALIGN_CENTER_VERTICAL | wxRIGHT,FromDIP(gap/2)); };
    auto button=[&](const wxString& name,const char* path,const wxString& help,std::function<void()> action) {
        auto* item=iconButton(this,name,path);
        item->SetToolTip(help.empty() ? name : name+" ("+help+")");
        item->Bind(wxEVT_BUTTON,[action=std::move(action)](wxCommandEvent&) { action(); });
        place(item);
        return item;
    };
    play_=button("Play",playIcon,"",[this] { toggle(); });
    play_->SetToolTip("Play or Pause (Space)");
    button("Stop","M6 6H18V18H6Z","back to the start",[this] { run([this] { playback_.stop(); }); });
    button("Restart","M5 12A7 7 0 1 0 8 6.3 M8 2.5V6.5H12","play from the start",[this] { run([this] { playback_.restart(); }); });
    row_->AddSpacer(FromDIP(gap));
    using Move=TimelineView::Move;
    auto move=[this](Move to) { return [this,to] { view_->go(to); }; };
    button("First Frame","M6 5V19 M19 5L10 12L19 19Z","",move(Move::Start));
    button("Previous "+boundary,"M12 6L6 12L12 18 M19 6L13 12L19 18","Up",move(Move::PreviousBoundary));
    button("Previous Frame","M15 6L9 12L15 18",",",move(Move::PreviousFrame));
    button("Next Frame","M9 6L15 12L9 18",".",move(Move::NextFrame));
    button("Next "+boundary,"M5 6L11 12L5 18 M12 6L18 12L12 18","Down",move(Move::NextBoundary));
    button("Last Frame","M18 5V19 M5 5L14 12L5 19Z","",move(Move::End));
    row_->AddSpacer(FromDIP(gap));
    readout_=new wxStaticText(this,wxID_ANY,"");
    readout_->SetName("Playhead");
    place(readout_);
    row_->AddSpacer(FromDIP(gap));
    loop_=iconToggle(this,"Repeat Preview","M4 11V10A3 3 0 0 1 7 7H19 M16 4L19 7L16 10 M20 13V14A3 3 0 0 1 17 17H5 M8 14L5 17L8 20",*play_);
    loop_->SetToolTip("Repeat Preview (does not change whether the clip loops in the game)");
    loop_->Bind(wxEVT_TOGGLEBUTTON,[this](wxCommandEvent&) { run([this] { playback_.setLoop(loop_->GetValue()); }); });
    place(loop_);
    speed_=compactButton(this,"1x","Preview speed (does not change the FPS of the clip)");
    speed_->SetName("Preview Speed");
    speed_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) { speedMenu(); });
    place(speed_);
    button("Start Preview Here","M7 4V20 M7 12H19 M15 8L19 12L15 16","[",[this] { run([this] { playback_.startHere(); }); });
    button("End Preview Here","M17 4V20 M5 12H17 M9 8L5 12L9 16","]",[this] { run([this] { playback_.endHere(); }); });
    button("Preview Whole Clip","M4 6V18 M20 6V18 M4 12H20","",[this] { run([this] { playback_.setRange({}); }); });
    row_->AddSpacer(FromDIP(gap));
    button("Zoom Timeline Out","M5 12H19","-",[this] { view_->zoom(.8); });
    button("Zoom Timeline In","M5 12H19 M12 5V19","+",[this] { view_->zoom(1.25); });
    button("Fit Timeline","M4 6V18 M20 6V18 M8 12H16 M10 9L7 12L10 15 M14 9L17 12L14 15","",[this] { view_->fit(); });
    more_=compactButton(this,"...","More timeline controls");
    more_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) {
        wxMenu popup;
        for (auto* item : row_->GetChildren())
            if (item->IsWindow() && !item->IsShown() && item->GetWindow()!=readout_ && item->GetWindow()!=speed_) overflowItem(popup,item->GetWindow());
        if (!speed_->IsShown()) popup.Bind(wxEVT_MENU,[this](wxCommandEvent&) { CallAfter([this] { speedMenu(); }); },popup.Append(wxID_ANY,"Preview Speed...")->GetId());
        more_->PopupMenu(&popup);
    });
    place(more_);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    layout->Add(row_,0,wxEXPAND | wxTOP | wxBOTTOM,FromDIP(gap/2));
    SetSizer(layout);
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e) { e.Skip(); fitRow(*this,*row_,*more_); });
}
void TimelineBar::run(const std::function<void()>& change)
{
    view_->cancel();
    change();
    changed_();
}
void TimelineBar::toggle()
{
    run([this] { if (playback_.playing()) playback_.pause(); else playback_.play(); });
}
void TimelineBar::chooseSpeed(std::uint32_t units)
{
    run([this,units] { playback_.setSpeed(units); });
}
void TimelineBar::speedMenu()
{
    wxMenu popup;
    for (const double speed : speeds) {
        const auto units=*animation::playbackSpeedUnits(speed);
        auto* item=popup.AppendRadioItem(wxID_ANY,speedText(units));
        item->Check(units==playback_.speed());
        popup.Bind(wxEVT_MENU,[this,units](wxCommandEvent&) { chooseSpeed(units); },item->GetId());
    }
    PopupMenu(&popup);
}
bool TimelineBar::key(const wxKeyEvent& event)
{
    if (event.CmdDown() || event.AltDown() || event.RawControlDown() || !playback_.playable()) return false;
    switch (event.GetKeyCode()) {
        case WXK_SPACE: toggle(); return true;
        case '[': run([this] { playback_.startHere(); }); return true;
        case ']': run([this] { playback_.endHere(); }); return true;
        default: return false;
    }
}
void TimelineBar::show()
{
    const auto& clip=playback_.timing();
    const bool ready=playback_.playable();
    auto enable=[this](const wxString& name,bool on) { if (auto* item=control(name); item->IsEnabled()!=on) item->Enable(on); };
    for (auto* child : GetChildren()) if (dynamic_cast<wxButton*>(child) && child!=more_ && child->IsEnabled()!=(clip.length>0)) child->Enable(clip.length>0);
    for (const char* name : {"Stop","Restart","Repeat Preview","Preview Speed","Start Preview Here","End Preview Here"}) enable(name,ready);
    if (play_->IsEnabled()!=ready) play_->Enable(ready);
    enable("Preview Whole Clip",playback_.limited());
    setIcon(*play_,playback_.playing() ? "Pause" : "Play",playback_.playing() ? pauseIcon : playIcon);
    if (loop_->GetValue()!=playback_.loop()) loop_->SetValue(playback_.loop());
    bool fits=true;
    if (const auto label=speedText(playback_.speed()); speed_->GetLabel()!=label) { speed_->SetLabel(label); fits=false; }
    const auto now=clip.length ? readoutText(playback_.frame(),clip) : wxString("No timeline frames yet");
    if (readout_->GetLabelText()!=now) readout_->SetLabelText(now);
    // As wide as its longest text, so that nothing moves during playback.
    const auto widest=readout_->GetTextExtent(clip.length ? readoutText(clip.length-1,clip) : now).x+FromDIP(gap);
    if (readout_->GetMinSize().x!=widest) { readout_->SetMinSize({widest,-1}); fits=false; }
    if (!fits) fitRow(*this,*row_,*more_);
}
wxControl* TimelineBar::control(const wxString& name) const
{
    return dynamic_cast<wxControl*>(wxWindow::FindWindowByName(name,this));
}
} // namespace kit

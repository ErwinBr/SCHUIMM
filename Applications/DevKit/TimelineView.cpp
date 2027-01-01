#include "TimelineView.h"
#include "Design.h"
#include "ToolRow.h"
#include <algorithm>
#include <cmath>
#include <wx/dcbuffer.h>
#include <wx/settings.h>

namespace kit {
using namespace schuimm::editor::visual;
namespace {
constexpr int rulerHeight=22, usualFrame=44, widestFrame=240, edgeZone=16;
}

TimelineView::TimelineView(wxWindow* parent, int laneHeight, Actions actions)
    : wxWindow(parent,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxWANTS_CHARS | wxBORDER_NONE), actions_(std::move(actions))
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    scale_.pixels=FromDIP(usualFrame);
    bar_=new wxScrollBar(this,wxID_ANY);
    SetMinSize({-1,FromDIP(rulerHeight+laneHeight)+bar_->GetBestSize().y});
    Bind(wxEVT_PAINT,[this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e) { e.Skip(); fitScroll(); Refresh(false); });
    Bind(wxEVT_LEFT_DOWN,[this](wxMouseEvent& e) {
        SetFocus();
        if (dragging()) return;
        last_=e.GetPosition();
        if (ruler().Contains(last_)) {
            if (!length_) return;
            gesture_=Gesture::Scrub;
            CaptureMouse();
            motion(last_);
        } else if (press(e)) {
            gesture_=Gesture::Lane;
            CaptureMouse();
        }
        if (dragging()) edge_.Start(30);
    });
    Bind(wxEVT_MOTION,[this](wxMouseEvent& e) {
        if (dragging()) motion(e.GetPosition());
        else hover(e.GetPosition());
    });
    Bind(wxEVT_LEFT_UP,[this](wxMouseEvent& e) {
        if (!dragging()) return;
        motion(e.GetPosition());
        if (!dragging()) return; // The gesture lost its clip.
        const bool lane=gesture_==Gesture::Lane;
        end();
        if (lane) release();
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
wxRect TimelineView::lane() const
{
    const auto size=GetClientSize();
    const int top=FromDIP(rulerHeight);
    return {0,top,size.x,std::max(0,size.y-top-bar_->GetBestSize().y)};
}
void TimelineView::fitScroll()
{
    const auto area=lane();
    bar_->SetSize(0,area.y+area.height,area.width,bar_->GetBestSize().y);
    if (fresh_ && area.width>0) {
        // Short clips at the usual size. Longer ones as a whole, while that still reads well.
        scale_.fit(length_,area.width,FromDIP(usualFrame));
        scale_.pixels=std::max(scale_.pixels,FromDIP(usualFrame)/8.);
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
    fitScroll();
    Refresh(false);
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
    if (!length_) { cancel(); return; }
    if (const auto to=frameAt(point.x); to!=frame_) actions_.seek(to);
}
void TimelineView::scrollOn()
{
    if (!dragging() || (gesture_==Gesture::Lane && !scrolls())) return;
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
    const bool lane=gesture_==Gesture::Lane;
    end();
    if (lane) dropped();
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
TimelineBar::TimelineBar(wxWindow* parent, const wxString& boundary)
    : wxPanel(parent), row_(new wxBoxSizer(wxHORIZONTAL))
{
    SetName("Timeline controls");
    auto place=[this](wxWindow* control) { row_->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT,FromDIP(gap/2)); };
    auto button=[&](const wxString& name,const char* path,const char* help,std::function<void()> run) {
        auto* control=iconButton(this,name,path);
        control->SetToolTip(name+(*help ? text(" (")+help+")" : wxString()));
        control->Bind(wxEVT_BUTTON,[this,run=std::move(run)](wxCommandEvent&) { if (view_) run(); });
        place(control);
    };
    using Move=TimelineView::Move;
    auto move=[this](Move to) { return [this,to] { view_->go(to); }; };
    button("First Frame","M6 5V19 M19 5L10 12L19 19Z","",move(Move::Start));
    button("Previous "+boundary,"M12 6L6 12L12 18 M19 6L13 12L19 18","Up",move(Move::PreviousBoundary));
    button("Previous Frame","M15 6L9 12L15 18",",",move(Move::PreviousFrame));
    button("Next Frame","M9 6L15 12L9 18",".",move(Move::NextFrame));
    button("Next "+boundary,"M5 6L11 12L5 18 M12 6L18 12L12 18","Down",move(Move::NextBoundary));
    button("Last Frame","M18 5V19 M5 5L14 12L5 19Z","",move(Move::End));
    row_->AddSpacer(FromDIP(gap));
    button("Zoom Timeline Out","M5 12H19","-",[this] { view_->zoom(.8); });
    button("Zoom Timeline In","M5 12H19 M12 5V19","+",[this] { view_->zoom(1.25); });
    button("Fit Timeline","M4 6V18 M20 6V18 M8 12H16 M10 9L7 12L10 15 M14 9L17 12L14 15","",[this] { view_->fit(); });
    row_->AddSpacer(FromDIP(gap));
    readout_=new wxStaticText(this,wxID_ANY,"");
    readout_->SetName("Playhead");
    place(readout_);
    more_=compactButton(this,"...","More timeline controls");
    more_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) {
        wxMenu popup;
        for (auto* item : row_->GetChildren())
            if (item->IsWindow() && !item->IsShown() && item->GetWindow()!=readout_) overflowItem(popup,item->GetWindow());
        more_->PopupMenu(&popup);
    });
    place(more_);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    layout->Add(row_,0,wxEXPAND | wxTOP | wxBOTTOM,FromDIP(gap/2));
    SetSizer(layout);
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e) { e.Skip(); fitRow(*this,*row_,*more_); });
}
void TimelineBar::show(std::uint64_t frame, std::uint64_t length, int fps)
{
    const auto number=[](std::uint64_t n) { return static_cast<unsigned long long>(n); };
    for (auto* child : GetChildren()) if (dynamic_cast<wxButton*>(child) && child!=more_) child->Enable(length>0);
    wxString now="No timeline frames yet";
    if (length) {
        now=wxString::Format("Frame %llu (0 to %llu)",number(frame),number(length-1));
        if (fps>0) now+="    "+text(secondsText(frame,fps));
    }
    if (readout_->GetLabelText()==now) return;
    readout_->SetLabelText(now);
    fitRow(*this,*row_,*more_);
}
wxButton* TimelineBar::button(const wxString& name) const
{
    return dynamic_cast<wxButton*>(wxWindow::FindWindowByName(name,this));
}
} // namespace kit

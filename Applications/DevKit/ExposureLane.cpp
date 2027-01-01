#include "ExposureLane.h"
#include "Design.h"
#include <algorithm>
#include <cmath>
#include <wx/dcbuffer.h>
#include <wx/settings.h>

namespace kit {
using namespace schuimm::editor::visual;
namespace {
constexpr int laneHeight=78, frameWidth=44, pictureSize=40, grab=5, longest=int(schuimm::animation::maxClipLength);
}

ExposureLane::ExposureLane(wxWindow* parent, const schuimm::editor::Session& owner, Actions actions)
    : wxWindow(parent,wxID_ANY,wxDefaultPosition,wxDefaultSize,wxWANTS_CHARS | wxBORDER_NONE), actions_(std::move(actions))
{
    SetName("Exposures");
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    const double density=GetContentScaleFactor();
    pictures_=std::make_unique<Thumbnails>(owner,int(std::lround(FromDIP(pictureSize)*density)),density,[this] { Refresh(false); });
    scale_.pixels=FromDIP(frameWidth);
    bar_=new wxScrollBar(this,wxID_ANY);
    SetMinSize({-1,FromDIP(laneHeight)+bar_->GetBestSize().y});
    Bind(wxEVT_PAINT,[this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE,[this](wxSizeEvent& e) { e.Skip(); fitScroll(); Refresh(false); });
    Bind(wxEVT_LEFT_DOWN,&ExposureLane::down,this);
    Bind(wxEVT_LEFT_DCLICK,[this](wxMouseEvent& e) { if (hit(e.GetPosition())>=0) actions_.open(); });
    Bind(wxEVT_MOTION,&ExposureLane::motion,this);
    Bind(wxEVT_LEFT_UP,&ExposureLane::up,this);
    Bind(wxEVT_MOUSEWHEEL,&ExposureLane::wheel,this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); });
    Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); Refresh(false); e.Skip(); });
    Bind(wxEVT_SET_FOCUS,[this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_KEY_DOWN,[this](wxKeyEvent& e) {
        if (e.GetKeyCode()==WXK_ESCAPE && dragging()) cancel();
        else if (e.GetKeyCode()==WXK_TAB) Navigate(e.ShiftDown() ? wxNavigationKeyEvent::IsBackward : wxNavigationKeyEvent::IsForward);
        else if (!dragging()) actions_.key(e);
    });
    Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent& e) {
        cancel();
        const int at=e.GetPosition()==wxDefaultPosition ? -1 : hit(ScreenToClient(e.GetPosition()));
        if (at>=0 && !selected_.contains(at)) actions_.pick({at},clip_->exposures[std::size_t(at)].start);
        actions_.menu();
    });
    auto scrolled=[this](wxScrollEvent& e) {
        if (!clip_) return;
        // The bar counts in steps, because a clip may be a million timeline frames long.
        const double width=lane().width,hidden=std::max(0.,double(clip_->length)-scale_.visible(width));
        const int most=bar_->GetRange()-bar_->GetThumbSize();
        scale_.left=most>0 ? hidden*e.GetPosition()/most : 0;
        scale_.clamp(clip_->length,width);
        Refresh(false);
    };
    for (const auto& type : {wxEVT_SCROLL_THUMBTRACK,wxEVT_SCROLL_CHANGED,wxEVT_SCROLL_LINEUP,wxEVT_SCROLL_LINEDOWN,wxEVT_SCROLL_PAGEUP,wxEVT_SCROLL_PAGEDOWN})
        bar_->Bind(type,scrolled);
    onAppearance(*this,[this] { Refresh(false); });
}
wxRect ExposureLane::lane() const
{
    const auto size=GetClientSize();
    return {0,0,size.x,std::max(0,size.y-bar_->GetBestSize().y)};
}
void ExposureLane::fitScroll()
{
    const auto area=lane();
    bar_->SetSize(0,area.height,area.width,bar_->GetBestSize().y);
    constexpr int steps=10000;
    const double length=clip_ ? double(clip_->length) : 0,visible=scale_.visible(area.width);
    scale_.clamp(clip_ ? clip_->length : 0,area.width);
    const bool needed=length>visible && area.width>0;
    const int thumb=needed ? std::clamp(int(steps*visible/length),1,steps-1) : steps;
    bar_->SetScrollbar(needed ? int((steps-thumb)*scale_.left/(length-visible)) : 0,thumb,steps,thumb);
    bar_->Enable(needed);
}
void ExposureLane::show(const ClipView* clip, Indices selected, std::uint64_t frame, bool writable)
{
    if (clip!=clip_ || !writable) cancel();
    clip_=clip;
    selected_=std::move(selected);
    frame_=frame;
    writable_=writable;
    if (selected_.empty()) anchor_=-1;
    else if (!selected_.contains(anchor_)) anchor_=*selected_.begin();
    fitScroll();
    Refresh(false);
}
void ExposureLane::reveal(const Indices& exposures)
{
    if (!clip_ || exposures.empty() || std::size_t(*exposures.rbegin())>=clip_->exposures.size()) return;
    const auto& first=clip_->exposures[std::size_t(*exposures.begin())];
    const auto& last=clip_->exposures[std::size_t(*exposures.rbegin())];
    scale_.reveal(double(first.start),double(last.start+last.hold),clip_->length,lane().width);
    fitScroll();
    Refresh(false);
}
void ExposureLane::cancel()
{
    if (drag_==Drag::None) return;
    drag_=Drag::None;
    if (HasCapture()) ReleaseMouse();
    actions_.say({});
    Refresh(false);
}
wxRect ExposureLane::block(const Exposure& e) const
{
    const auto area=lane();
    // Far edges stay within the range of native coordinates.
    const double from=std::max(scale_.x(double(e.start)),-10.),to=std::min(scale_.x(double(e.start+e.hold)),area.width+10.);
    const int left=int(std::lround(from));
    return {left,area.y,std::max(1,int(std::lround(to))-left),area.height};
}
int ExposureLane::hit(wxPoint p) const
{
    if (!clip_ || clip_->exposures.empty() || !lane().Contains(p)) return -1;
    const double frame=scale_.frame(p.x);
    return frame>=double(clip_->length) ? -1 : clip_->at(std::uint64_t(std::max(0.,frame)))->index;
}
int ExposureLane::edgeAt(wxPoint p) const
{
    if (!clip_ || clip_->exposures.empty() || !lane().Contains(p)) return -1;
    const double reach=FromDIP(grab);
    const int before=hit({std::max(0,p.x-int(reach)),p.y});
    if (before<0) return -1;
    const auto& e=clip_->exposures[std::size_t(before)];
    return std::abs(scale_.x(double(e.start+e.hold))-p.x)<=reach ? before : -1;
}
int ExposureLane::boundary(wxPoint p) const
{
    if (!clip_) return 0;
    const int at=hit({std::clamp(p.x,0,std::max(0,lane().width-1)),lane().height/2});
    if (at<0) return int(clip_->exposures.size());
    const auto& e=clip_->exposures[std::size_t(at)];
    return scale_.frame(p.x)*2<double(e.start*2+e.hold) ? at : at+1;
}
wxPoint ExposureLane::centre(int i) const
{
    const auto r=block(clip_->exposures.at(std::size_t(i)));
    return {r.x+r.width/2,r.y+r.height/2};
}
wxPoint ExposureLane::edge(int i) const
{
    const auto& e=clip_->exposures.at(std::size_t(i));
    return {int(std::lround(scale_.x(double(e.start+e.hold)))),lane().height/2};
}

void ExposureLane::paint()
{
    wxAutoBufferedPaintDC dc(this);
    const auto background=wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW),ink=wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
    dc.SetBackground(wxBrush(colour(Role::Canvas)));
    dc.Clear();
    dc.SetFont(font(*this,Style::Body).Smaller());
    const auto area=lane();
    if (!clip_ || clip_->exposures.empty()) {
        dc.SetTextForeground(colour(Role::Disabled));
        dc.DrawLabel(clip_ ? "Add artwork to this clip, or drop it here." : "Add a clip first.",area,wxALIGN_CENTRE);
        return;
    }
    const int pad=FromDIP(3),line=dc.GetCharHeight();
    // From the first visible block to the last one.
    for (auto i=std::size_t(clip_->at(std::uint64_t(scale_.left))->index);i<clip_->exposures.size();++i) {
        const auto& e=clip_->exposures[i];
        const auto r=block(e);
        if (r.x>=area.width) break;
        const bool chosen=selected_.contains(e.index);
        dc.SetPen(wxPen(chosen ? colour(Role::Selection) : e.defect.empty() ? colour(Role::Grid) : colour(Role::Error),FromDIP(chosen ? 2 : 1)));
        dc.SetBrush(wxBrush(chosen ? colour(Role::Selection) : background));
        dc.DrawRectangle(wxRect(r).Deflate(1,FromDIP(2)));
        const wxDCClipper clip(dc,wxRect(r).Deflate(FromDIP(2)));
        const wxRect picture(r.x+pad,r.y+pad,std::min(r.width-2*pad,FromDIP(pictureSize)),FromDIP(pictureSize));
        if (picture.width>0) pictures_->draw(dc,picture,e.drawing);
        dc.SetTextForeground(chosen ? wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT) : ink);
        const int below=r.y+FromDIP(pictureSize)+pad;
        dc.DrawText(wxControl::Ellipsize(text(e.title()),dc,wxELLIPSIZE_MIDDLE,std::max(1,r.width-2*pad)),r.x+pad,below);
        // The number alone when there is no room for the word.
        auto held=wxString::Format("Hold %u",e.hold);
        if (dc.GetTextExtent(held).x>r.width-2*pad) held=held.Mid(5);
        if (below+2*line<=area.GetBottom()) dc.DrawText(held,r.x+pad,below+line);
    }
    // The timeline frame on the canvas.
    const int now=int(std::lround(scale_.x(double(frame_))));
    dc.SetPen(wxPen(colour(Role::Error),FromDIP(2)));
    if (now>=-1 && now<=area.width) dc.DrawLine(now+1,area.y,now+1,area.GetBottom());
    if (drag_==Drag::Move || drag_==Drag::Hold) {
        const auto& exposures=clip_->exposures;
        const auto frame=drag_==Drag::Hold ? exposures[std::size_t(grabbed_)].start+std::uint64_t(hold_) :
            std::size_t(to_)<exposures.size() ? exposures[std::size_t(to_)].start : clip_->length;
        const int x=int(std::lround(std::clamp(scale_.x(double(frame)),1.,double(area.width-1))));
        dc.SetPen(wxPen(colour(Role::Selection),FromDIP(3)));
        dc.DrawLine(x,area.y,x,area.GetBottom());
    }
    if (HasFocus()) {
        dc.SetPen(wxPen(colour(Role::Selection),1,wxPENSTYLE_DOT));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawRectangle(area);
    }
}

void ExposureLane::down(wxMouseEvent& event)
{
    SetFocus();
    if (!clip_ || dragging()) return;
    start_=event.GetPosition();
    keep_=false;
    if (const int edge=edgeAt(start_); edge>=0 && writable_ && !event.HasModifiers() && !event.ShiftDown()) {
        grabbed_=edge;
        hold_=int(clip_->exposures[std::size_t(edge)].hold);
        drag_=Drag::Hold;
        CaptureMouse();
        return;
    }
    const int at=hit(start_);
    if (at<0) { actions_.pick({},clip_->length); return; }
    const auto frame=std::uint64_t(std::max(0.,scale_.frame(start_.x)));
    auto next=selected_;
    if (event.ShiftDown() && anchor_>=0) {
        next.clear();
        for (int i=std::min(anchor_,at);i<=std::max(anchor_,at);++i) next.insert(i);
    } else if (event.CmdDown()) {
        if (!next.erase(at)) next.insert(at);
        anchor_=at;
    } else if (!next.contains(at)) {
        next={at};
        anchor_=at;
    } else keep_=true; // A click without a drag leaves only this one.
    actions_.pick(std::move(next),frame); // Ends any gesture, so this one starts after it.
    if (!clip_ || std::size_t(at)>=clip_->exposures.size()) return;
    grabbed_=at;
    drag_=Drag::Press;
    CaptureMouse();
}
void ExposureLane::motion(wxMouseEvent& event)
{
    const auto p=event.GetPosition();
    if (drag_==Drag::None) {
        SetCursor(writable_ && edgeAt(p)>=0 ? wxCursor(wxCURSOR_SIZEWE) : wxNullCursor);
        if (const int at=hit(p); at>=0) {
            const auto& e=clip_->exposures[std::size_t(at)];
            const auto tip=text(e.title())+wxString::Format("\nFrames %llu to %llu",static_cast<unsigned long long>(e.start),
                static_cast<unsigned long long>(e.start+e.hold-1))+(e.defect.empty() ? wxString() : "\n"+text(e.defect));
            if (GetToolTipText()!=tip) SetToolTip(tip);
        } else UnsetToolTip();
        return;
    }
    if (!clip_ || std::size_t(grabbed_)>=clip_->exposures.size()) { cancel(); return; }
    if (drag_==Drag::Hold) {
        const auto& e=clip_->exposures[std::size_t(grabbed_)];
        const double moved=double(p.x-start_.x)/scale_.pixels;
        hold_=int(std::clamp(double(e.hold)+std::round(moved),1.,double(longest)));
        actions_.say(text(e.title())+wxString::Format("    Hold %d",hold_));
    } else {
        if (!writable_ || selected_.empty() || (drag_==Drag::Press && std::abs(p.x-start_.x)<FromDIP(grab))) return;
        drag_=Drag::Move;
        // Near an edge the lane follows.
        const double width=lane().width;
        if (p.x<FromDIP(16)) scale_.left-=.25;
        if (p.x>width-FromDIP(16)) scale_.left+=.25;
        fitScroll();
        to_=boundary(p);
        actions_.say(wxString::Format("Move to position %d",to_+1));
    }
    Refresh(false);
}
void ExposureLane::up(wxMouseEvent& event)
{
    if (!dragging()) return;
    motion(event);
    const auto drag=drag_;
    cancel();
    if (!clip_) return;
    if (drag==Drag::Hold && hold_!=int(clip_->exposures[std::size_t(grabbed_)].hold)) actions_.hold(grabbed_,hold_);
    else if (drag==Drag::Hold) actions_.pick({grabbed_},clip_->exposures[std::size_t(grabbed_)].start);
    else if (drag==Drag::Move) {
        // Dropping a block where it is changes nothing.
        const int first=*selected_.begin(),last=*selected_.rbegin();
        const bool together=last-first+1==int(selected_.size());
        if (!together || to_<first || to_>last+1) actions_.move(selected_,to_);
    } else if (keep_) {
        anchor_=grabbed_;
        actions_.pick({grabbed_},std::uint64_t(std::max(0.,scale_.frame(start_.x))));
    }
}
void ExposureLane::wheel(wxMouseEvent& event)
{
    if (!clip_ || dragging() || event.GetWheelDelta()<=0) return;
    const double steps=double(event.GetWheelRotation())/event.GetWheelDelta();
    // The lane has one direction, so every wheel scrolls it.
    scale_.left+=(event.GetWheelAxis()==wxMOUSE_WHEEL_HORIZONTAL ? steps : -steps)*FromDIP(40)/scale_.pixels;
    fitScroll();
    Refresh(false);
}
} // namespace kit
